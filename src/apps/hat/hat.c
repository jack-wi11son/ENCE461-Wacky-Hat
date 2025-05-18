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

/*
 * NOTE: you must define ADXL345_ADDRESS in target.h for this to compile.
 */
#ifndef ADXL345_ADDRESS
#error ADXL345_ADDRESS must be defined
#endif

#define PACER_RATE 20
#define ACCEL_POLL_RATE 20

#define RADIO_CHANNEL 69
#define RADIO_ADDRESS 0x0693456789LL
#define RADIO_PAYLOAD_SIZE 32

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
    uint8_t count = 0;
    nrf24_t *nrf;


    twi_t adxl345_twi;
    adxl345_t *adxl345;
    int ticks = 0;
    int count = 0;

    // Redirect stdio to USB serial
    usb_serial_stdio_init ();

    pio_config_set (LED_ERROR_PIO, PIO_OUTPUT_HIGH);
    pio_output_set (LED_ERROR_PIO, !LED_ACTIVE);
    pio_config_set (LED_STATUS_PIO, PIO_OUTPUT_HIGH);
    pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);

    pio_config_set (BUTTON_PIO, PIO_INPUT);

    // Enable radio regulator if present.
    pio_config_set (RADIO_POWER_ENABLE_PIO, PIO_OUTPUT_HIGH);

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

    pacer_init (PACER_RATE);

    // Radio INIT
    nrf = nrf24_init (&nrf24_cfg);
    if (! nrf)
        panic (LED_ERROR_PIO, 3);

    

    while (1)
    {
        /* Wait until next clock tick.  */
        pacer_wait ();
        
        ticks++;
        if (ticks < PACER_RATE / ACCEL_POLL_RATE)
            continue;
        ticks = 0;

        //pio_output_toggle (LED_STATUS_PIO);

        /* Read in the accelerometer data.  */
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

                printf ("x: %5d  y: %5d  z: %5d\n", accel[0], accel[1], accel[2]);
                printf ("Throttle: %5d  Steering: %5d\n", throttle, steering);
                printf ("%d\n", pio_input_get(BUTTON_PIO));
                pio_output_toggle (LED_STATUS_PIO);
            }
            else
            {
                printf ("ERROR: failed to read acceleration\n");
            }
        }

    }
}
