#include <stdio.h>
// núcleo do FreeRTOS (tarefas e filas)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
// drivers da Espressif para controlar o hardware (Pinos e PWM)
#include "driver/gpio.h"
#include "driver/ledc.h"
// Inclui bibliotecas para contagem de tempo (necessário para o Ultrassom)
#include "esp_timer.h"
#include "rom/ets_sys.h"

// --- MAPEAMENTO DE HARDWARE (PINOS) ---
// Define o pino D13 como o Gatilho (Trigger) do sensor ultrassônico
#define PIN_TRIG       13
// Define o pino D14 para enviar o sinal PWM ao Servo Motor
#define PIN_SERVO      14
// Define o pino D27 para ler o retorno (Echo) do sensor ultrassônico
#define PIN_ECHO       27
// Define o pino D25 para o polo positivo do Buzzer
#define PIN_BUZZER     25
// Define o pino D32 para o LED Verde (Indica "Siga"/Aberto)
#define PIN_LED_VERDE  32  
// Define o pino D33 para o LED Vermelho (Indica "Pare"/Fechado)
#define PIN_LED_VERM   33  

// --- PARÂMETROS DO SISTEMA ---
// Distância em centímetros para considerar que há um carro
#define DIST_ATIVACAO  10   
// Tempo (em ms) que a cancela espera após o carro sair antes de fechar
#define TEMPO_SEGURANCA 2000 

// --- CONFIGURAÇÃO DO PWM (SERVO) ---
// Usa o Timer 0 do hardware do ESP32
#define SERVO_TIMER    LEDC_TIMER_0
// Define modo de baixa velocidade (padrão para ESP32)
#define SERVO_MODE     LEDC_LOW_SPEED_MODE
// Usa o Canal 0 de PWM
#define SERVO_CHANNEL  LEDC_CHANNEL_0
// Define resolução de 13 bits (valores de 0 a 8191) para precisão
#define SERVO_RES      LEDC_TIMER_13_BIT
// Valor PWM correspondente a 0 graus (Cancela Fechada)
#define DUTY_FECHADO   205  
// Valor PWM correspondente a 180 graus (Cancela Aberta)
#define DUTY_ABERTO    1024 

// --- OBJETOS DO FREERTOS ---
// Declara um ponteiro para a Fila de Mensagens
QueueHandle_t xFilaComandos;
// Define um tipo de dado "Comando_t" para organizar as mensagens da fila
typedef enum { CMD_ABRIR } Comando_t;

// --- VARIÁVEL COMPARTILHADA ---
// 'volatile' avisa o compilador que esta variável pode mudar a qualquer momento
// por outra parte do código (outra Task), impedindo otimizações indevidas.
// Ela guarda a distância lida para que a Task de Controle possa vê-la.
volatile float g_distancia_atual = 100.0;

// --- FUNÇÕES DE HARDWARE ---

// Função para configurar o PWM do Servo Motor
void setup_servo() {
    // Configura o temporizador do PWM 
    ledc_timer_config_t timer_conf = {
        .speed_mode = SERVO_MODE, .timer_num = SERVO_TIMER,
        .duty_resolution = SERVO_RES, .freq_hz = 50, .clk_cfg = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer_conf); // Aplica a configuração do timer

    // Configura o canal (liga o Timer ao Pino D14)
    ledc_channel_config_t channel_conf = {
        .speed_mode = SERVO_MODE, .channel = SERVO_CHANNEL,
        .timer_sel = SERVO_TIMER, .intr_type = LEDC_INTR_DISABLE,
        .gpio_num = PIN_SERVO, .duty = DUTY_FECHADO, .hpoint = 0
    };
    ledc_channel_config(&channel_conf); // Aplica a configuração do canal
}

// Função simples para mudar a posição do servo
void mover_servo(int duty) {
    // Define o novo ciclo de trabalho (posição)
    ledc_set_duty(SERVO_MODE, SERVO_CHANNEL, duty);
    // Atualiza o hardware para efetivar a mudança
    ledc_update_duty(SERVO_MODE, SERVO_CHANNEL);
}

// Função para ler o sensor HC-SR04 manualmente
float ler_ultrassom() {
    // Garante que o Trig está baixo antes de começar
    gpio_set_level(PIN_TRIG, 0);
    ets_delay_us(2); // Espera 2 microssegundos

    // Envia um pulso de 10us (microssegundos) para iniciar a medição
    gpio_set_level(PIN_TRIG, 1);
    ets_delay_us(10);
    gpio_set_level(PIN_TRIG, 0);

    // Marca o tempo atual do sistema
    int64_t start = esp_timer_get_time();
    
    // Espera o pino ECHO ir para HIGH (início do retorno do som)
    while(gpio_get_level(PIN_ECHO) == 0) {
        // Se demorar mais de 30ms, assume erro (timeout) e retorna -1
        if (esp_timer_get_time() - start > 30000) return -1;
    }

    // Marca o tempo exato que o ECHO subiu
    int64_t echo_start = esp_timer_get_time();
    
    // Espera o pino ECHO voltar para LOW (fim do retorno do som)
    while(gpio_get_level(PIN_ECHO) == 1) {
        // Timeout de segurança
        if (esp_timer_get_time() - echo_start > 30000) return -1;
    }
    // Marca o tempo exato que o ECHO desceu
    int64_t echo_end = esp_timer_get_time();

    // Calcula a distância: (Tempo * Velocidade do Som 0.034 cm/us) dividido por 2 (ida e volta)
    return (float)(echo_end - echo_start) * 0.034 / 2.0;
}

// ==========================================
// TASK 1: SENSOR (ALTA PRIORIDADE)
// 
// Descrição de Funcionamento: Esta é a tarefa "Vigia". Ela roda com prioridade máxima porque a 
//  detecção do veículo não pode esperar.
// 1. Ela lê o sensor ultrassônico repetidamente.
// 2. Ela atualiza a variável global g_distancia_atual para que a outra task saiba se tem carro.
// 3. Se a distância for menor que 10cm, ela envia uma mensagem (CMD_ABRIR) para a fila.
// 4. Ela usa xQueueSend com tempo de espera 0, ou seja, se a fila estiver cheia, ela não trava 
//    esperando; ela descarta e continua monitorando, garantindo agilidade.
// 
// ==========================================

void Task_Sensor(void *pvParameters) {
    // Configura o pino TRIG como saída
    gpio_set_direction(PIN_TRIG, GPIO_MODE_OUTPUT);
    // Configura o pino ECHO como entrada
    gpio_set_direction(PIN_ECHO, GPIO_MODE_INPUT);

    printf("[SENSOR] Monitoramento Iniciado.\n");

    // Loop Infinito da Task
    while (1) {
        // Chama a função auxiliar para obter a distância em cm
        float cm = ler_ultrassom();
        
        // Se a leitura for válida (> 0), atualiza a variável global
        // Isso permite que a Task de Controle saiba a distância em tempo real
        if (cm > 0) {
            g_distancia_atual = cm;
        }

        // Verifica a lógica de gatilho: Carro a menos de 10cm
        if (cm > 0 && cm < DIST_ATIVACAO) {
            // Cria o comando para abrir
            Comando_t cmd = CMD_ABRIR;
            
            // Tenta enviar para a Fila. Timeout é 0 (não bloqueante).
            // Se a fila estiver cheia, ignora o comando nesta volta.
            xQueueSend(xFilaComandos, &cmd, 0);
        }

        // Coloca a Task para dormir por 100ms
        // Isso libera a CPU para as outras tasks rodarem
        vTaskDelay(pdMS_TO_TICKS(100)); 
    }
}

// ==========================================
// TASK 2: ATUAÇÃO, SEGURANÇA E ALARME (MÉDIA PRIORIDADE)
//
// Descrição de Funcionamento: Esta é a tarefa "Gerente". Ela controla toda a lógica mecânica e 
//  de segurança.
// 1. Ela fica dormindo (portMAX_DELAY) até receber um comando na fila. Isso economiza energia 
// e CPU.
// 2. Ao acordar, ela liga o LED Verde e abre a Cancela.
// 3. Segurança (Interlock): Ela entra num loop while que impede o fechamento enquanto 
// g_distancia_atual indicar um carro.
// 4. Alarme: Dentro desse loop de segurança, ela conta o tempo. Se ficar bloqueada por 5 segundos,
//    ela apita o Buzzer para avisar obstrução.
// 5. Quando o carro sai, ela espera mais um pouco, fecha a cancela e volta para o LED Vermelho.
//
// ==========================================

void Task_Controle(void *pvParameters) {
    // Inicializa o PWM do Servo
    setup_servo();
    // Configura pinos de saída para Buzzer e LEDs
    gpio_set_direction(PIN_BUZZER, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_LED_VERDE, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_LED_VERM, GPIO_MODE_OUTPUT);
    
    // Define estado inicial: Cancela Fechada
    mover_servo(DUTY_FECHADO);
    // LED Verde apagado
    gpio_set_level(PIN_LED_VERDE, 0);
    // LED Vermelho aceso (Pare)
    gpio_set_level(PIN_LED_VERM, 1);

    // Variável para receber o comando da fila
    Comando_t cmd;

    // Loop Infinito da Task
    while (1) {
        // Função Bloqueante: A Task para aqui e espera indefinidamente (portMAX_DELAY)
        // até chegar algo na fila. Só consome CPU quando chega mensagem.
        if (xQueueReceive(xFilaComandos, &cmd, portMAX_DELAY) == pdPASS) {
            
            printf("[CANCELA] Abrindo...\n");
            
            // --- INÍCIO DA SEQUÊNCIA DE ABERTURA ---
            // Apaga vermelho
            gpio_set_level(PIN_LED_VERM, 0);
            // Acende verde
            gpio_set_level(PIN_LED_VERDE, 1);
            
            // Beep curto indicando início de movimento
            gpio_set_level(PIN_BUZZER, 1);
            vTaskDelay(pdMS_TO_TICKS(150)); // Espera 150ms
            gpio_set_level(PIN_BUZZER, 0);

            // Move o servo para 180 graus (Aberto)
            mover_servo(DUTY_ABERTO);

            // --- LOOP DE SEGURANÇA (INTERLOCK) ---
            // Variável local para contar quanto tempo a cancela fica travada
            int contador_tempo_bloqueado = 0; 

            // Enquanto a distância for menor que 10cm (carro embaixo), NÃO SAIA DAQUI.
            // Lê a variável global atualizada pela Task Sensor.
            while (g_distancia_atual < DIST_ATIVACAO) {
                // Espera 100ms antes de checar de novo
                vTaskDelay(pdMS_TO_TICKS(100));
                
                // Incrementa contador de tempo
                contador_tempo_bloqueado++;

                // Se o contador chegar a 50 (50 * 100ms = 5 segundos)
                if (contador_tempo_bloqueado >= 50) {
                    printf("[ALERTA] Cancela Bloqueada!\n");
                    
                    // Emite Alerta Sonoro de Obstrução
                    gpio_set_level(PIN_BUZZER, 1);
                    vTaskDelay(pdMS_TO_TICKS(200));
                    gpio_set_level(PIN_BUZZER, 0);
                    
                    // Zera o contador para contar mais 5 segundos
                    contador_tempo_bloqueado = 0;
                }
            }
            
            // Se saiu do while, o carro foi embora.
            printf("[CANCELA] Caminho livre.\n");
            
            // Aguarda Margem de Segurança (2 segundos)
            vTaskDelay(pdMS_TO_TICKS(TEMPO_SEGURANCA));

            // Limpa a fila de comandos.
            // Motivo: Enquanto o carro estava parado, o sensor mandou vários comandos "ABRIR".
            // Se não limparmos, a cancela tentaria abrir de novo imediatamente.
            xQueueReset(xFilaComandos);

            // --- FECHAMENTO ---
            printf("[CANCELA] Fechando...\n");
            
            // Alerta Sonoro de Fechamento (3 bips)
            for(int i=0; i<3; i++){
                gpio_set_level(PIN_BUZZER, 1);
                vTaskDelay(pdMS_TO_TICKS(100));
                gpio_set_level(PIN_BUZZER, 0);
                vTaskDelay(pdMS_TO_TICKS(100));
            }

            // Move servo para 0 graus (Fechado)
            mover_servo(DUTY_FECHADO);
            
            // Retorna LEDs para estado original
            gpio_set_level(PIN_LED_VERDE, 0);
            gpio_set_level(PIN_LED_VERM, 1);
        }
    }
}

// ==========================================
// TASK 3: LOG (BAIXA PRIORIDADE)
//
// Descrição de Funcionamento: É uma tarefa de fundo. Ela apenas imprime o estado atual do 
// sistema no monitor serial. Serve para provar que o FreeRTOS está alternando entre tarefas
// de alta e baixa prioridade.
//
// ==========================================
void Task_Log(void *pvParameters) {
    while(1) {
        // Imprime a distância lida para debug
        // Isso prova que o sistema não está travado
        printf("[SYSTEM] Distancia no Sensor: %.1f cm\n", g_distancia_atual);
        // Executa a cada 2 segundos
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

// ==========================================
// FUNÇÃO PRINCIPAL
//
// É o ponto de entrada. Ela cria a Fila e inicia as 3 Tasks, definindo o tamanho da memória 
// (Stack) e a prioridade de cada uma.
//
// ==========================================
void app_main(void) {
    // Cria uma fila que pode guardar até 10 comandos do tipo Comando_t
    xFilaComandos = xQueueCreate(10, sizeof(Comando_t));

    // Verifica se a fila foi criada com sucesso (tem memória suficiente)
    if (xFilaComandos != NULL) {
        // Cria a Task Sensor com Prioridade 5 (A MAIS ALTA)
        xTaskCreate(Task_Sensor,   "Sensor",   2048, NULL, 5, NULL);
        
        // Cria a Task Controle com Prioridade 3 (MÉDIA)
        xTaskCreate(Task_Controle, "Controle", 2048, NULL, 3, NULL);
        
        // Cria a Task Log com Prioridade 1 (BAIXA)
        xTaskCreate(Task_Log,      "Logger",   2048, NULL, 1, NULL);
        
        // Mensagem inicial
        printf("--- Sistema de Cancela Inteligente (Pinagem Otimizada) ---\n");
    }
}