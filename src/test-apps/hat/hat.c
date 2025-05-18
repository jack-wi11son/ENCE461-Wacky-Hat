/* File:   adxl345_test1.c
   Author: M. P. Hayes, UCECE
   Date:   3 December 2022
   Descr:  Read from an ADXL345 accelerometer and write its output to the USB serial.
*/
#include <stdio.h>
#include "usb_serial.h"
#include "pio.h"
#include "delay.h"
#include "target.h"
#include "pacer.h"
#include "adxl345.h"
#include "panic.h"
#include "pwm.h"

#include "nrf24.h"

/*
 * NOTE: you must define ADXL345_ADDRESS in target.h for this to compile.
 */
#ifndef ADXL345_ADDRESS
#error ADXL345_ADDRESS must be defined
#endif

#define PACER_RATE 100
#define ACCEL_POLL_RATE 50

#define RADIO_CHANNEL 69
#define RADIO_ADDRESS 0x0693456789LL
#define RADIO_PAYLOAD_SIZE 32

// Buzzer control frequency and duty cycle
#define PWM_FREQ_HZ 500  // Frequency of the PWM signal (in Hz)
#define BUZZER_DUTY 50   // Duty cycle percentage (50% duty cycle)

#define BUZZER_PWM_PIN PA17_PIO  // Pin for the buzzer (example: PA17)

pwm_t buzzer_pwm;

void set_buzzer(void)
{
    // Set the buzzer duty cycle (fixed at 50% in this case)
    pwm_duty_set(buzzer_pwm, PWM_DUTY_DIVISOR(PWM_FREQ_HZ, BUZZER_DUTY));
}

static twi_cfg_t adxl345_twi_cfg =
{
    .channel = TWI_CHANNEL_0,
    .period = TWI_PERIOD_DIVISOR (100000), // 100 kHz
    .slave_addr = 0
};


int main (void)
{
    spi_cfg_t spi_cfg =
        {
            .channel = 0,
            .clock_speed_kHz = 1000,
            .cs = RADIO_CS_PIO,
            .mode = SPI_MODE_0,
            .cs_mode = SPI_CS_MODE_FRAME,
            .bits = 8
        };
    nrf24_cfg_t nrf24_cfg =
        {
            .channel = RADIO_CHANNEL,
            .address = RADIO_ADDRESS,
            .payload_size = RADIO_PAYLOAD_SIZE,
            .ce_pio = RADIO_CE_PIO,
            .irq_pio = RADIO_IRQ_PIO,
            .spi = spi_cfg,
        };
    //uint8_t count = 0;
    nrf24_t *nrf;


    twi_t adxl345_twi;
    adxl345_t *adxl345;
    int ticks = 0;
    int count = 0;
    bool ACK = 0;

    // Redirect stdio to USB serial
    usb_serial_stdio_init ();

    pio_config_set (LED_ERROR_PIO, PIO_OUTPUT_HIGH);
    pio_output_set (LED_ERROR_PIO, !LED_ACTIVE);
    pio_config_set (LED_STATUS_PIO, PIO_OUTPUT_HIGH);
    pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);

    pio_config_set (BUTTON_PIO, PIO_INPUT);

    // Enable radio regulator if present.
    pio_config_set (RADIO_POWER_ENABLE_PIO, PIO_OUTPUT_HIGH);
    delay_ms (100);

    // Initialise the TWI (I2C) bus for the ADXL345
    adxl345_twi = twi_init (&adxl345_twi_cfg);

    delay_ms(1000);

    if (! adxl345_twi)
        panic (LED_ERROR_PIO, 1);

    // Initialise the ADXL345
    adxl345 = adxl345_init (adxl345_twi, ADXL345_ADDRESS);

    delay_ms(1000);

    if (! adxl345)
        panic (LED_ERROR_PIO, 2);

    // Radio INIT
    nrf = nrf24_init (&nrf24_cfg);
    if (! nrf)
        panic (LED_ERROR_PIO, 3);
    
    
    pwm_cfg_t cfg = {
        .period = PWM_PERIOD_DIVISOR(PWM_FREQ_HZ),
        .duty = PWM_DUTY_DIVISOR(PWM_FREQ_HZ, BUZZER_DUTY),
        .align = PWM_ALIGN_LEFT,
        .polarity = PWM_POLARITY_HIGH,
        .stop_state = PIO_OUTPUT_LOW
    };

    // Initialize the buzzer PWM pin (e.g., PA17)
    cfg.pio = BUZZER_PWM_PIN;
    buzzer_pwm = pwm_init(&cfg);

    pwm_channels_start(pwm_channel_mask(buzzer_pwm));

    pacer_init (PACER_RATE);

    bool block1 = 0;

    uint32_t countrx = 0; 
    uint32_t counttx = 0; 
    uint32_t rxcycle = 10; 
    uint32_t txcycle = 50; 

    while (1)
    {
        char buffertx[RADIO_PAYLOAD_SIZE];
        char bufferrx[RADIO_PAYLOAD_SIZE];
        uint8_t bytesrx = 0;

        /* Wait until next clock tick.  */
        pacer_wait ();
        
        ticks++;
        if (ticks < PACER_RATE / ACCEL_POLL_RATE)
            continue;
        ticks = 0;
        

        /* Read in the accelerometer data.  */
        if (counttx >= txcycle) {
            if (! adxl345_is_ready (adxl345))
            {
                count++;
                printf ("Waiting for accelerometer to be ready... %d\n", count);
            }
            else
            {
                int16_t accel[3];
                if (adxl345_accel_read (adxl345, accel))
                {
                    // Mapping Accel output to %
                    // Throttle (Forward Positive)
                    int16_t throttle = (accel[1] * 100) / 135;
                    // Steering (Right Positive)
                    int16_t steering = (accel[0] * 100) / 135;

                    // Cap limits
                    throttle = (throttle < -100) ? -100 : ((throttle > 100) ? 100 : throttle);

                    steering = (steering < -100) ? -100 : ((steering > 100) ? 100 : steering);

                    snprintf (buffertx, sizeof (buffertx), "%d %d\r\n", throttle, steering);
                    //snprintf (buffertx, sizeof (buffertx), "69 %d\r\n", count++);

                    if (! nrf24_write (nrf, buffertx, RADIO_PAYLOAD_SIZE))
                        pio_output_set (LED_ERROR_PIO, LED_ACTIVE);
                    else
                        pio_output_set (LED_ERROR_PIO, !LED_ACTIVE);
                    

                    //printf ("x: %5d  y: %5d  z: %5d\n", accel[0], accel[1], accel[2]);
                    printf("ACK:%d\n", ACK);
                    //printf ("Throttle: %5d  Steering: %5d\n", throttle, steering);
                    pio_output_toggle (LED_STATUS_PIO);
                }
                else
                {
                    printf ("ERROR: failed to read acceleration\n");
                }
            }
            counttx = 0;
            block1 = 1;
        } else {
            counttx += 1;
        }

        if (countrx >= rxcycle) {
            if (block1 == 0) {
                printf ("lOOP%d\r\n", 1);
                bytesrx = nrf24_read (nrf, bufferrx, RADIO_PAYLOAD_SIZE);
                //nrf24_listen(nrf);
                if (bytesrx != 0)
                {
                    bufferrx[bytesrx] = 0;
                    printf ("Bumper %s\r\n", bufferrx);
                    if (strcmp(bufferrx, "1\r\n") == 0) {
                        pwm_duty_set(buzzer_pwm, PWM_DUTY_DIVISOR(PWM_FREQ_HZ, BUZZER_DUTY));
                        printf("ON\n");
                    } else {
                        pwm_duty_set(buzzer_pwm, PWM_DUTY_DIVISOR(PWM_FREQ_HZ, 0));
                        printf("OFF\n");
                    }
                    //pio_output_toggle (LED_ERROR_PIO);
                }
                countrx = 0;
            } else {
                block1 = 0;
            }
        } else {
            countrx += 1;
        }

    }
}
