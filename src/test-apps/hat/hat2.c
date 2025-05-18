#include "nrf24.h"

#include "pio.h"

#include "stdio.h"

#include <stdint.h>  

#include <stddef.h>

#include <ctype.h>

#include "delay.h"

#include "pwm.h"

#include "target.h"

#include "pacer.h"

#include "usb_serial.h"

#include "adxl345.h"

#include "panic.h"

 

// --- Definitions ---

#define X_CENTER   1

#define Y_CENTER   2

#define X_MAX     100

#define Y_MAX     100

 

#define PACER_RATE 20

#define ACCEL_POLL_RATE 20

 

#define RADIO_CHANNEL 4

#define RADIO_ADDRESS 0x0123456788LL

#define RADIO_PAYLOAD_SIZE 32

 

#define BUZZ_DEFAULT_FREQ_HZ   1000

#define PACER_PERIOD_MS   (1000 / PACER_RATE)

 

/* How often to transmit steering commands */

#define TX_PERIOD_MS        200            // 5 Hz

#define TX_PERIOD_TICKS     (TX_PERIOD_MS / (1000 / PACER_RATE))

 

// --- Global Hardware References ---

static adxl345_t *adxl345;

static nrf24_t *nrf;

volatile bool bumper_hit_flag = false;

 

// --- PWM Configuration for Buzzer ---

static const pwm_cfg_t pwm_buzzer_cfg = {

    .pio = BUZZ_PWM_PIO,                    // Pin to drive the buzzer

    .period = PWM_PERIOD_DIVISOR(BUZZ_DEFAULT_FREQ_HZ),  // Set period for the frequency

    .duty = PWM_DUTY_DIVISOR(BUZZ_DEFAULT_FREQ_HZ, 50),  // Set duty cycle to 50% for continuous tone

    .align = PWM_ALIGN_LEFT,                 // Align to the left

    .polarity = PWM_POLARITY_HIGH,           // High polarity for buzzer

    .stop_state = PIO_OUTPUT_LOW            // Ensure the buzzer is off when not active

};

 

// --- Melody Table Format ---

typedef struct {

    uint16_t freq_hz;      // Frequency of the note (0 = rest)

    uint16_t dur_ms;       // Duration of the note in milliseconds

} note_t;

 

// Example melody – Mario Kart start lights (short)

const note_t mario_intro[] = {

    {988, 150}, {0, 50}, {988, 150}, {0, 50},

    {784, 150}, {0, 200},

    {0, 0}  /* terminator */

};

 

// --- State Machine for Melody Playback ---

static const note_t *melody = NULL;

static uint16_t note_tck = 0;      // Time remaining (loop-ticks)

static uint8_t note_idx = 0;

static bool playing = false;

 

 

// --- PWM Configuration for Buzzer ---

static pwm_t buzzer_pwm = NULL;

 

 

// --- Utility Functions ---

static int map_range(int val, int max) {

    if (val >  max) val =  max;

    if (val < -max) val = -max;

    return (val * 100) / max;

}

 

// --- Initialization Functions ---

void accel_init(void) {

    static twi_cfg_t twi_cfg = {

        .channel = TWI_CHANNEL_0,

        .period = TWI_PERIOD_DIVISOR(100000),

        .slave_addr = 0

    };

 

    twi_t adxl345_twi = twi_init(&twi_cfg);

    if (!adxl345_twi) panic(LED_ERROR_PIO, 1);

 

    adxl345 = adxl345_init(adxl345_twi, ADXL345_ADDRESS);

    if (!adxl345) panic(LED_ERROR_PIO, 2);

}

 

void radio_init(void) {

    spi_cfg_t spi_cfg = {

        .channel = 0,

        .clock_speed_kHz = 1000,

        .cs = RADIO_CS_PIO,

        .mode = SPI_MODE_0,

        .cs_mode = SPI_CS_MODE_FRAME,

        .bits = 8

    };

 

    nrf24_cfg_t nrf24_cfg = {

        .channel = RADIO_CHANNEL,

        .address = RADIO_ADDRESS,

        .payload_size = RADIO_PAYLOAD_SIZE,

        .ce_pio = RADIO_CE_PIO,

        .irq_pio = RADIO_IRQ_PIO,

        .spi = spi_cfg,

    };

 

#ifdef RADIO_POWER_ENABLE_PIO

    pio_config_set(RADIO_POWER_ENABLE_PIO, PIO_OUTPUT_HIGH);

    delay_ms(10);

#endif

 

    nrf = nrf24_init(&nrf24_cfg);

    if (!nrf) panic(LED_ERROR_PIO, 2);

}

 

// --- Combined Processing Function ---

void process_accel_and_send(void) {

    static int ticks = 0;

    static int count = 0;

    static uint8_t tx_tick = 0;

 

    ticks++;

    if (ticks < PACER_RATE / ACCEL_POLL_RATE)

        return;

    ticks = 0;

 

    pio_output_toggle(LED_STATUS_PIO);

 

    if (!adxl345_is_ready(adxl345)) {

        printf("Waiting for accelerometer... %d\n", ++count);

        return;

    }

 

    int16_t accel[3];

    if (!adxl345_accel_read(adxl345, accel)) {

        printf("ERROR: failed to read acceleration\n");

        return;

    }

 

    int x = accel[0] - X_CENTER;

    int y = accel[1] - Y_CENTER;

 

    int turn  = map_range(x, X_MAX);

    int speed = map_range(y, Y_MAX);

 

    int left_duty  = speed + turn;

    int right_duty = speed - turn;

 

    // Clamp to -100..100

    if (left_duty  > 100) left_duty  = 100;

    if (left_duty  < -100) left_duty  = -100;

    if (right_duty > 100) right_duty = 100;

    if (right_duty < -100) right_duty = -100;

 

    if (++tx_tick < TX_PERIOD_TICKS)      // stay in RX this tick

        return;

    tx_tick = 0;                          // time to send

 

    char buffer[RADIO_PAYLOAD_SIZE];

    snprintf(buffer, sizeof(buffer), "%d,%d", left_duty, right_duty);

 

    uint8_t sent = nrf24_write(nrf, buffer, RADIO_PAYLOAD_SIZE);

 

    if (sent == RADIO_PAYLOAD_SIZE)          // TX OK

        pio_output_set(LED_ERROR_PIO, 1);

    else                                     // TX failed / no ACK

        pio_output_set(LED_ERROR_PIO, 0);

 

    /* jump straight back to receive mode for the next ~190 ms */

    nrf24_listen(nrf);

}

 

 

// --- Bumper Check Function ---

static void radio_check_bumper(nrf24_t *nrf) {

    char buffer[RADIO_PAYLOAD_SIZE + 1];

 

    /* empty the RX FIFO completely so we don't miss bursts */

    uint8_t bytes;

    while ((bytes = nrf24_read(nrf, buffer, RADIO_PAYLOAD_SIZE)) != 0) {

        buffer[bytes] = '\0';  /* NUL-terminate for printf */

        printf("%s\n", buffer);  /* Print the buffer content */

 

        if (!bumper_hit_flag && buffer[0] == '1')

            bumper_hit_flag = true;

    }

}

 

// --- PWM Buzzer Control Functions ---

void buzzer_on(uint16_t freq_hz) {

    if (!buzzer_pwm) {

        buzzer_pwm = pwm_init(&pwm_buzzer_cfg);

        if (!buzzer_pwm) panic(LED_ERROR_PIO, 1);  // Handle error if PWM init fails

    }

 

    uint32_t period = PWM_PERIOD_DIVISOR(freq_hz);  // Set period for the note frequency

    pwm_period_set(buzzer_pwm, period);

    pwm_channels_start(pwm_channel_mask(buzzer_pwm));  // Start PWM

}

 

void buzzer_off(void) {

    if (buzzer_pwm) {

        pwm_stop(buzzer_pwm);  // Stop PWM (turn off buzzer)

    }

}

 

// --- Melody Playback Logic ---

void buzzer_play(const note_t *score) {

    melody = score;

    note_idx = 0;

    note_tck = 0;  // Force load of first note on next service

    playing = true;

}

 

void buzzer_service(void) {

    if (!playing)

        return;

 

    if (note_tck) {

        note_tck--;

        return;

    }

 

    uint16_t freq = melody[note_idx].freq_hz;

    uint16_t dur = melody[note_idx].dur_ms;

 

    if (dur == 0) {

        buzzer_off();

        playing = false;

        return;

    }

 

    if (freq == 0)

        buzzer_off();  // Rest

    else

        buzzer_on(freq);   // Tone

 

    note_tck = (dur + PACER_PERIOD_MS - 1) / PACER_PERIOD_MS;

    note_idx++;

}

 

// --- Unified Main Function ---

int main(void) {

    usb_serial_stdio_init();

    pio_config_set(LED_ERROR_PIO, PIO_OUTPUT_LOW);

    pio_config_set(LED_STATUS_PIO, PIO_OUTPUT_HIGH);

 

    accel_init();

    radio_init();

    pacer_init(PACER_RATE);

 

    while (1) {

        pacer_wait();

        process_accel_and_send();

        radio_check_bumper(nrf);

 

        // If bumper hit, play melody

        if (bumper_hit_flag) {

            buzzer_play(mario_intro);  // Start melody when bumper hit

            bumper_hit_flag = false;

        }

 

        buzzer_service();  // Non-blocking melody playback

    }

}