#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_timer.h"
#include "rom/ets_sys.h"

// --- PINOS (TODOS NO LADO ESQUERDO AGORA) ---
#define PIN_TRIG       13
#define PIN_SERVO      14
#define PIN_ECHO       27
#define PIN_BUZZER     25  // <--- MUDANÇA AQUI (Era 16/RX2)
#define PIN_LED_VERDE  32  
#define PIN_LED_VERM   33  

// --- CONFIGURAÇÕES ---
#define DIST_ATIVACAO  10   // cm para ativar
#define TEMPO_SEGURANCA 2000 // Tempo extra após o carro sair para fechar

// Config PWM Servo
#define SERVO_TIMER    LEDC_TIMER_0
#define SERVO_MODE     LEDC_LOW_SPEED_MODE
#define SERVO_CHANNEL  LEDC_CHANNEL_0
#define SERVO_RES      LEDC_TIMER_13_BIT
#define DUTY_FECHADO   205  // ~0 graus
#define DUTY_ABERTO    1024 // ~180 graus

// --- COMUNICAÇÃO E GLOBAIS ---
QueueHandle_t xFilaComandos;
typedef enum { CMD_ABRIR } Comando_t;

volatile float g_distancia_atual = 100.0; 

// --- FUNÇÕES DE HARDWARE ---

void setup_servo() {
    ledc_timer_config_t timer_conf = {
        .speed_mode = SERVO_MODE, .timer_num = SERVO_TIMER,
        .duty_resolution = SERVO_RES, .freq_hz = 50, .clk_cfg = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer_conf);
    ledc_channel_config_t channel_conf = {
        .speed_mode = SERVO_MODE, .channel = SERVO_CHANNEL,
        .timer_sel = SERVO_TIMER, .intr_type = LEDC_INTR_DISABLE,
        .gpio_num = PIN_SERVO, .duty = DUTY_FECHADO, .hpoint = 0
    };
    ledc_channel_config(&channel_conf);
}

void mover_servo(int duty) {
    ledc_set_duty(SERVO_MODE, SERVO_CHANNEL, duty);
    ledc_update_duty(SERVO_MODE, SERVO_CHANNEL);
}

float ler_ultrassom() {
    gpio_set_level(PIN_TRIG, 0);
    ets_delay_us(2);
    gpio_set_level(PIN_TRIG, 1);
    ets_delay_us(10);
    gpio_set_level(PIN_TRIG, 0);

    int64_t start = esp_timer_get_time();
    while(gpio_get_level(PIN_ECHO) == 0) {
        if (esp_timer_get_time() - start > 30000) return -1;
    }
    int64_t echo_start = esp_timer_get_time();
    while(gpio_get_level(PIN_ECHO) == 1) {
        if (esp_timer_get_time() - echo_start > 30000) return -1;
    }
    int64_t echo_end = esp_timer_get_time();
    return (float)(echo_end - echo_start) * 0.034 / 2.0;
}

// ==========================================
// TASK 1: SENSOR (ALTA PRIORIDADE)
// ==========================================
void Task_Sensor(void *pvParameters) {
    gpio_set_direction(PIN_TRIG, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_ECHO, GPIO_MODE_INPUT);

    printf("[SENSOR] Monitoramento Iniciado.\n");

    while (1) {
        float cm = ler_ultrassom();
        
        if (cm > 0) {
            g_distancia_atual = cm;
        }

        if (cm > 0 && cm < DIST_ATIVACAO) {
            Comando_t cmd = CMD_ABRIR;
            xQueueSend(xFilaComandos, &cmd, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(100)); 
    }
}

// ==========================================
// TASK 2: ATUAÇÃO, SEGURANÇA E ALARME (MÉDIA PRIORIDADE)
// ==========================================
void Task_Controle(void *pvParameters) {
    setup_servo();
    gpio_set_direction(PIN_BUZZER, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_LED_VERDE, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_LED_VERM, GPIO_MODE_OUTPUT);
    
    mover_servo(DUTY_FECHADO);
    gpio_set_level(PIN_LED_VERDE, 0);
    gpio_set_level(PIN_LED_VERM, 1);

    Comando_t cmd;

    while (1) {
        if (xQueueReceive(xFilaComandos, &cmd, portMAX_DELAY) == pdPASS) {
            
            printf("[CANCELA] Abrindo...\n");
            
            // Abre
            gpio_set_level(PIN_LED_VERM, 0);
            gpio_set_level(PIN_LED_VERDE, 1);
            
            gpio_set_level(PIN_BUZZER, 1);
            vTaskDelay(pdMS_TO_TICKS(150));
            gpio_set_level(PIN_BUZZER, 0);

            mover_servo(DUTY_ABERTO);

            // --- LOOP DE SEGURANÇA ---
            int contador_tempo_bloqueado = 0; 

            while (g_distancia_atual < DIST_ATIVACAO) {
                vTaskDelay(pdMS_TO_TICKS(100));
                
                contador_tempo_bloqueado++;
                // Alerta a cada 5 segundos (50 * 100ms)
                if (contador_tempo_bloqueado >= 30) {
                    printf("[ALERTA] Cancela Bloqueada!\n");
                    for(int i=0; i<2; i++){
                        gpio_set_level(PIN_BUZZER, 1);
                        vTaskDelay(pdMS_TO_TICKS(250));
                        gpio_set_level(PIN_BUZZER, 0);
                        vTaskDelay(pdMS_TO_TICKS(250));
                    }
                    contador_tempo_bloqueado = 0;
                }
            }
            
            printf("[CANCELA] Caminho livre.\n");
            vTaskDelay(pdMS_TO_TICKS(TEMPO_SEGURANCA));
            xQueueReset(xFilaComandos);

            // Fecha
            printf("[CANCELA] Fechando...\n");
            for(int i=0; i<3; i++){
                gpio_set_level(PIN_BUZZER, 1);
                vTaskDelay(pdMS_TO_TICKS(100));
                gpio_set_level(PIN_BUZZER, 0);
                vTaskDelay(pdMS_TO_TICKS(100));
            }

            mover_servo(DUTY_FECHADO);
            
            gpio_set_level(PIN_LED_VERDE, 0);
            gpio_set_level(PIN_LED_VERM, 1);
        }
    }
}

// ==========================================
// TASK 3: LOG (BAIXA PRIORIDADE)
// ==========================================
void Task_Log(void *pvParameters) {
    while(1) {
        printf("[SYSTEM] Distancia no Sensor: %.1f cm\n", g_distancia_atual);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void app_main(void) {
    xFilaComandos = xQueueCreate(10, sizeof(Comando_t));

    if (xFilaComandos != NULL) {
        xTaskCreate(Task_Sensor,   "Sensor",   2048, NULL, 5, NULL);
        xTaskCreate(Task_Controle, "Controle", 2048, NULL, 3, NULL);
        xTaskCreate(Task_Log,      "Logger",   2048, NULL, 1, NULL);
        
        printf("--- Sistema de Cancela Inteligente ---\n");
    }
}