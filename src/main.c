#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_err.h"
#include "esp_log.h"

// Cari driver SSD1306 bawaan ESP-IDF
#include "esp_lcd_panel_vendor.h"

#define BUTTON_PIN      GPIO_NUM_2
#define I2C_SDA_PIN     GPIO_NUM_23
#define I2C_SCL_PIN     GPIO_NUM_4
#define LCD_PIXEL_CLOCK_HZ (400 * 1000)
#define LCD_H_RES              128
#define LCD_V_RES              64

static const char *TAG = "MAIN_APP";
static QueueHandle_t gpio_evt_queue = NULL;
static esp_lcd_panel_handle_t panel_handle = NULL;

// Buffer lokal untuk layar monochrome (128x64 piksel / 8 bit per baris byte)
// SSD1306 menggunakan format 1 bit per piksel.
static uint8_t display_buffer[LCD_H_RES * (LCD_V_RES / 8)];

// Font 8x8 sederhana untuk menampilkan teks (Karakter ASCII 32 - 126)
extern const uint8_t font8x8_basic[96][8];
const uint8_t font8x8_basic[96][8] = {
    [0] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // Spasi
    ['K'-32] = {0x7F,0x08,0x14,0x22,0x41,0x00,0x00,0x00},
    ['l'-32] = {0x00,0x41,0x7F,0x40,0x00,0x00,0x00,0x00},
    ['i'-32] = {0x00,0x44,0x7D,0x40,0x00,0x00,0x00,0x00},
    ['k'-32] = {0x7F,0x08,0x14,0x22,0x41,0x00,0x00,0x00},
    [':'-32] = {0x00,0x00,0x24,0x00,0x00,0x00,0x00,0x00},
    ['0'-32] = {0x3E,0x51,0x49,0x45,0x3E,0x00,0x00,0x00},
    ['1'-32] = {0x00,0x42,0x7F,0x40,0x00,0x00,0x00,0x00},
    ['2'-32] = {0x42,0x61,0x51,0x49,0x46,0x00,0x00,0x00},
    ['3'-32] = {0x21,0x41,0x45,0x4B,0x31,0x00,0x00,0x00},
    ['4'-32] = {0x18,0x14,0x12,0x7F,0x10,0x00,0x00,0x00},
    ['5'-32] = {0x27,0x45,0x45,0x45,0x39,0x00,0x00,0x00},
    ['6'-32] = {0x3C,0x4A,0x49,0x49,0x30,0x00,0x00,0x00},
    ['7'-32] = {0x01,0x71,0x09,0x05,0x03,0x00,0x00,0x00},
    ['8'-32] = {0x36,0x49,0x49,0x49,0x36,0x00,0x00,0x00},
    ['9'-32] = {0x06,0x49,0x49,0x29,0x1E,0x00,0x00,0x00},
};

// Fungsi menggambar satu karakter font ke buffer layar
void oled_draw_char(int x, int page, char c) {
    if (c < 32 || c > 126) c = 32;
    for (int i = 0; i < 8; i++) {
        if (x + i < LCD_H_RES) {
            display_buffer[(page * LCD_H_RES) + x + i] = font8x8_basic[c - 32][i];
        }
    }
}

// Fungsi mencetak string teks ke buffer layar
void oled_print_string(int x, int page, const char *str) {
    while (*str) {
        oled_draw_char(x, page, *str++);
        x += 8;
    }
}

// Interrupt Service Routine (ISR) Tombol
static void IRAM_ATTR gpio_isr_handler(void* arg) {
    uint32_t gpio_num = (uint32_t) arg;
    xQueueSendFromISR(gpio_evt_queue, &gpio_num, NULL);
}

// Task utama untuk menghitung klik dan mengupdate layar
// static void button_counter_task(void* arg) {
//     uint32_t io_num;
//     int counter = 0;
//     char text_buffer[16];
//     TickType_t last_button_time = 0;

//     while (1) {
//         if (xQueueReceive(gpio_evt_queue, &io_num, portMAX_DELAY)) {
//             TickType_t current_time = xTaskGetTickCount();
            
//             // Debouncing 200 ms
//             if ((current_time - last_button_time) > pdMS_TO_TICKS(200)) { 
//                 counter++;
//                 ESP_LOGI(TAG, "Tombol ditekan! Counter: %d", counter);
                
//                 // Hapus buffer (Clear screen)
//                 memset(display_buffer, 0, sizeof(display_buffer));
                
//                 // Mengisi teks baru ke buffer
//                 oled_print_string(24, 1, "IOT COUNTER");
//                 sprintf(text_buffer, "Klik: %d", counter);
//                 oled_print_string(32, 4, text_buffer);
                
//                 // Kirim seluruh buffer data baru ke layar OLED
//                 esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, LCD_H_RES, LCD_V_RES, display_buffer);
                
//                 last_button_time = current_time;
//             }
//         }
//     }
// }

// Task utama untuk menghitung klik dan mengupdate layar
static void button_counter_task(void* arg) {
    uint32_t io_num;
    int counter = 0;
    char text_buffer[32]; // Diperbesar ke 32 byte untuk mencegah batas overflow
    TickType_t last_button_time = 0;

    while (1) {
        if (xQueueReceive(gpio_evt_queue, &io_num, portMAX_DELAY)) {
            TickType_t current_time = xTaskGetTickCount();
            
            // Debouncing 200 ms
            if ((current_time - last_button_time) > pdMS_TO_TICKS(200)) { 
                counter++;
                ESP_LOGI(TAG, "Tombol ditekan! Counter: %d", counter);
                
                // Hapus buffer (Clear screen)
                memset(display_buffer, 0, sizeof(display_buffer));
                
                // Mengisi teks baru ke buffer
                oled_print_string(24, 1, "IOT COUNTER");
                
                // Menggunakan snprintf untuk memastikan kepastian alokasi batas memori
                snprintf(text_buffer, sizeof(text_buffer), "Klik: %d", counter);
                oled_print_string(32, 4, text_buffer);
                
                // Kirim seluruh buffer data baru ke layar OLED
                esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, LCD_H_RES, LCD_V_RES, display_buffer);
                
                last_button_time = current_time;
            }
        }
    }
}


void app_main(void) {
    ESP_LOGI(TAG, "Menginisialisasi driver internal esp_lcd...");

    // 1. Konfigurasi Bus I2C Master menggunakan Driver Baru
    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .sda_io_num = I2C_SDA_PIN,
        .scl_io_num = I2C_SCL_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus_handle;
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_config, &bus_handle));

    // 2. Pasang IO Panel SSD1306 ke Bus I2C
    esp_lcd_panel_io_handle_t io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t io_config = {
        .dev_addr = 0x3C, // Alamat I2C default OLED SSD1306
        .scl_speed_hz = LCD_PIXEL_CLOCK_HZ,
        .control_phase_bytes = 1,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .dc_bit_offset = 6,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(bus_handle, &io_config, &io_handle));

    // 3. Menginisialisasi Driver Panel SSD1306 bawaan ESP-IDF
    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1, // Ubah jika menggunakan pin reset fisik
        .bits_per_pixel = 1,
    };
    // Menggunakan pembuat panel bawaan untuk SSD1306
    extern esp_err_t esp_lcd_new_panel_ssd1306(const esp_lcd_panel_io_handle_t io, const esp_lcd_panel_dev_config_t *panel_dev_config, esp_lcd_panel_handle_t *ret_panel);
    ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(io_handle, &panel_config, &panel_handle));

    // 4. Nyalakan Layar
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));

    // Bersihkan layar awal & cetak pesan pertama
    memset(display_buffer, 0, sizeof(display_buffer));
    oled_print_string(24, 1, "IOT COUNTER");
    oled_print_string(32, 4, "Klik: 0");
    esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, LCD_H_RES, LCD_V_RES, display_buffer);

    // 5. Konfigurasi GPIO Tombol Input (Pull-Up)
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_NEGEDGE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BUTTON_PIN),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_ENABLE
    };
    gpio_config(&io_conf);

    // 6. RTOS Task & Interrupt Setup
    gpio_evt_queue = xQueueCreate(10, sizeof(uint32_t));
    xTaskCreate(button_counter_task, "button_counter_task", 3072, NULL, 10, NULL);

    gpio_install_isr_service(0);
    gpio_isr_handler_add(BUTTON_PIN, gpio_isr_handler, (void*) BUTTON_PIN);

    ESP_LOGI(TAG, "Sistem Siap Menggunakan Driver Bawaan `esp_lcd`!");
}
