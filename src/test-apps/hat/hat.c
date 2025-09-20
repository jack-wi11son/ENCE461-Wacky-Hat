/* File:   adxl345_test1.c
   Author: M. P. Hayes, UCECE
   Date:   3 December 2022
   Descr:  Read from an ADXL345 accelerometer and write its output to the USB serial.
*/

// Full mode or led only mode for testing without radio or accel
//#define FULL_MODE

#include <stdio.h>
#include "usb_serial.h"
#include "pio.h"
#include "delay.h"
#include "target.h"
#include "pacer.h"
#include "adxl345.h"
#include "panic.h"
#include "pwm.h"
#include "melody.h"
#include <string.h>
#include "adc.h"
#include "nrf24.h"
#include "sam4s.h"
#include "mcu.h"
#include "mcu_sleep.h"
#include "math.h"
#include "ledtape.h"
#include "ledbuffer.h"


/*
 * NOTE: you must define ADXL345_ADDRESS in target.h for this to compile.
 */
#ifndef ADXL345_ADDRESS
#error ADXL345_ADDRESS must be defined
#endif

#define PACER_RATE 500
#define CYCLE_RATE 500

#define RADIO_CHANNEL 69
#define RADIO_ADDRESS 0x0693456789LL
#define RADIO_PAYLOAD_SIZE 32

// Buzzer control frequency and duty cycle
#define PWM_FREQ_HZ 500  // Frequency of the PWM signal (in Hz)
#define BUZZER_DUTY 0   // Duty cycle percentage (50% duty cycle)

//#define BUZZER_PWM_PIN PA17_PIO  // Pin for the buzzer (example: PA17)

pwm_t buzzer_pwm;

static twi_cfg_t adxl345_twi_cfg =
{
    .channel = TWI_CHANNEL_0,
    .period = TWI_PERIOD_DIVISOR (100000), // 100 kHz
    .slave_addr = 0
};

static const adc_cfg_t batt_adc_cfg =
{
    .bits = 12,
    .channels = BIT (BATTERY_ADC_CHANNEL),
    .trigger = ADC_TRIGGER_SW,
    .clock_speed_kHz = 1000
};

static const mcu_sleep_wakeup_t wakeups[] = {
    {PA0_PIO, false},   // Wake on low
};

static const mcu_sleep_cfg_t sleep_cfg = {
    .mode = MCU_SLEEP_MODE_BACKUP,  // or WAIT or SLEEP
    .debounce = 4,                  // Debounce in slow clock cycles (max 7)
    .wakeups = wakeups,
    .num_wakeups = ARRAY_SIZE(wakeups),
};

// Fancy LED cycling
static ledbuffer_t *leds;


// Get abs of integer
int abs(int integer)
{
    if (integer <0) {
        return integer * -1;
    }
    return integer;
}


// Set radio channel based on the dip switch positions
uint8_t set_radio_channel(void)
{
    bool sw1 = pio_input_get(RADIO_SW1);
    bool sw2 = pio_input_get(RADIO_SW2);
    if (sw1 && sw2) {
        return 69;
    } else if (sw1 && !sw2) {
        return 59;
    } else if (!sw1 && sw2) {
        return 49;
    } else if (!sw1 && !sw2) {
        return 39;
    } else {
        panic(LED_ERROR_PIO, 4);
        return 0;
    }
    return 0;
}

// Play very fast Imperial March https://github.com/robsoncouto/arduino-songs/tree/master
void playNote(void) {
    // iterate over the notes of the melody. 
    // Remember, the array is twice the number of notes (notes + durations)
    for (int thisNote = 0; thisNote < notes * 2; thisNote = thisNote + 2) {

        // calculates the duration of each note
        divider = melody[thisNote + 1];
        if (divider > 0) {
            // regular note, just proceed
            noteDuration = (wholenote) / divider;
        } else if (divider < 0) {
            // dotted notes are represented with negative durations!!
            noteDuration = (wholenote) / abs(divider);
            noteDuration *= 1.5; // increases the duration in half for dotted notes
        }

        // we only play the note for 90% of the duration, leaving 10% as a pause
        //tone(buzzer, melody[thisNote], noteDuration*0.9);
        pwm_duty_set(buzzer_pwm, PWM_DUTY_DIVISOR(melody[thisNote], 50));
        // Wait for the specief duration before playing the next note.
        delay_ms(noteDuration * 0.9);

        // stop the waveform generation before the next note.
        pwm_duty_set(buzzer_pwm, 0);
        delay_ms(noteDuration * 0.1);
    }
}


void playNote_tick(uint16_t rate)
{
    static uint16_t count = 0;
    static int freq = 500;          // Starting frequency in Hz
    static int direction = 1;       // 1 for up, -1 for down
    static const int step = 5;      // Frequency change per tick
    static const int freq_min = 500;
    static const int freq_max = 4000;

    if (++count >= (CYCLE_RATE / rate)) {
        count = 0;

        // Set PWM duty to generate tone
        pwm_duty_set(buzzer_pwm, PWM_DUTY_DIVISOR(freq, 50));

        // Update frequency
        freq += direction * step;

        // Change direction at bounds
        if (freq >= freq_max)
            direction = -1;
        else if (freq <= freq_min)
            direction = 1;
    }
}

// Provide the batt adc and a rate for LED to flash in Hz
bool check_low_voltage_and_flash(adc_t adc, uint8_t rate) {
    static uint16_t count = 0;
    static bool low_voltage_detected_latch = 0;
    uint16_t voltage[1];

    if (count > (CYCLE_RATE / rate)) {
        if (low_voltage_detected_latch) {
            // If low voltage, toggle LED at interval
            pio_output_toggle(LED_ERROR_PIO);
            count = 0;
        } else {
            adc_read (adc, voltage, sizeof(voltage));
            printf ("Voltage: %d\n", voltage[0]);

            // Check voltage once per call
            if (voltage[0] < LOW_VOLTAGE_ADC_THRESHOLD) {
                low_voltage_detected_latch = 1;
            } else {
                //low_voltage_detected = 0;
                pio_output_set(LED_ERROR_PIO, !LED_ACTIVE); // Turn off LED when voltage is okay
            }
            count = 0;
        }
    } else {
        count++;
    }
    return low_voltage_detected_latch;
}


void ledstrip_onecolour(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t leds[NUM_LEDS * 3];
    int i;

    for (i = 0; i < NUM_LEDS; i++)
    {
        // Set full green  GRB order
        leds[i * 3] = g;
        leds[i * 3 + 1] = r;
        leds[i * 3 + 2] = b;
    }

    ledtape_write (LEDTAPE_PIO, leds, NUM_LEDS * 3);
}

void ledstrip_flickercolour(uint16_t rate)
{
    static bool blue = false;
    static int count_led = 0;
    static uint16_t counter = 0;

    if (counter > CYCLE_RATE / rate) {
        if (count_led++ == NUM_LEDS)
        {
            // wait for a revolution
            ledbuffer_clear(leds);
            if (blue)
            {
                //RGB
                ledbuffer_set(leds, 0, 0, 0, 255);
                ledbuffer_set(leds, NUM_LEDS / 2, 0, 0, 255);
            }
            else
            {
                ledbuffer_set(leds, 0, 255, 241, 84);
                ledbuffer_set(leds, NUM_LEDS / 2, 255, 241, 84);
            }
            blue = !blue;
            count_led = 0;
        }

        ledbuffer_write (leds);
        ledbuffer_advance (leds, 1);
        counter = 0;
    } else {
        counter++;
    }

}

void hsv_to_rgb(float h, float s, float v, uint8_t* r, uint8_t* g, uint8_t* b)
{
    float c = v * s;
    float x = c * (1 - fabs(fmod(h / 60.0, 2) - 1));
    float m = v - c;

    float r1, g1, b1;

    if (h < 60) {
        r1 = c; g1 = x; b1 = 0;
    } else if (h < 120) {
        r1 = x; g1 = c; b1 = 0;
    } else if (h < 180) {
        r1 = 0; g1 = c; b1 = x;
    } else if (h < 240) {
        r1 = 0; g1 = x; b1 = c;
    } else if (h < 300) {
        r1 = x; g1 = 0; b1 = c;
    } else {
        r1 = c; g1 = 0; b1 = x;
    }

    *r = (r1 + m) * 255;
    *g = (g1 + m) * 255;
    *b = (b1 + m) * 255;
}

void ledstrip_rainbow(uint16_t rate, float brightness)
{
    static uint32_t counter = 0;
    static float base_hue = 0.0;
    

    if (counter > CYCLE_RATE / rate) {
        for (int count_rain = 0; count_rain < NUM_LEDS; count_rain++)
        {
            float hue = fmod(base_hue + (360.0 * count_rain / NUM_LEDS), 360.0);
            uint8_t r,g,b;
            hsv_to_rgb(hue, 1.0, brightness, &r, &g, &b);
            ledbuffer_set(leds, count_rain, r, g, b);
        }
        ledbuffer_write(leds);
        base_hue += 5;
        if (base_hue >= 360.0) {
            base_hue -= 360.0;
        }
        counter = 0;
    } else {
        counter++;
    }   
}


// Disable everything and sleep mode, resets on button press
void sleep_mode(twi_t adxl345_twi, adxl345_t *adxl345, nrf24_t *nrf, adc_t batt_adc, pwm_t buzzer_pwm)
{
    // Accel standby
    adxl345_standby(adxl345);

    // Shutdown TWI I2C
    twi_shutdown (adxl345_twi);

    // Shutdown radio
    nrf24_power_down (nrf);
    nrf24_shutdown(nrf);
    pio_output_set (RADIO_POWER_ENABLE_PIO, 0);

    // Shutdown ADC
    adc_shutdown (batt_adc);

    // Shutdown PWM
    pwm_stop (buzzer_pwm);
    pwm_shutdown();

    // Shutdown USB port
    usb_cdc_shutdown ();

    // Shutdown LEDtape
    ledstrip_onecolour(0,0,0);
    pio_output_set(LEDTAPE_PIO, 0);


    pio_output_set (LED_STATUS_PIO, LED_ACTIVE);
    pio_output_set (LED_ERROR_PIO, !LED_ACTIVE);
    delay_ms(2000);
    pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);
    delay_ms(100);
    pio_output_set (LED_STATUS_PIO, LED_ACTIVE);
    delay_ms(100);
    pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);
    delay_ms(100);
    pio_output_set (LED_STATUS_PIO, LED_ACTIVE);
    delay_ms(500);
    pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);



    // while(1) {
    //     if (!pio_input_get(BUTTON_PIO)) {
    //         mcu_reset();
    //         delay_ms(100);
    //     }
    // }

    // Configure button pin interrupt
    //pio_irq_config_set(BUTTON_PIO, PIO_IRQ_FALLING_EDGE);
    //pio_irq_enable(BUTTON_PIO);

    // // Lower system clocks and voltage
    // mcu_select_slowclock ();

    // // Enter sleep: CPU will wake on interrupt (e.g., button press)
    // cpu_wfi ();

    // // Return to normal power
    // //mcu_power_mode_normal();
    // mcu_init();

    mcu_sleep(&sleep_cfg);
    
    
    mcu_reset();
}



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
    pwm_cfg_t cfg = 
    {
        .period = PWM_PERIOD_DIVISOR(PWM_FREQ_HZ),
        .duty = PWM_DUTY_DIVISOR(PWM_FREQ_HZ, BUZZER_DUTY),
        .align = PWM_ALIGN_LEFT,
        .polarity = PWM_POLARITY_HIGH,
        .stop_state = PIO_OUTPUT_LOW
    };


    twi_t adxl345_twi;
    adxl345_t *adxl345;
    nrf24_t *nrf;
    adc_t batt_adc;

    int ticks = 0;
    int count = 0;
    bool ACK = 0;
    bool low_voltage = 0;

    // Redirect stdio to USB serial
    usb_serial_stdio_init ();

    pio_config_set (LED_ERROR_PIO, PIO_OUTPUT_HIGH);
    pio_output_set (LED_ERROR_PIO, !LED_ACTIVE);
    pio_config_set (LED_STATUS_PIO, PIO_OUTPUT_HIGH);
    pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);

    pio_config_set (BUTTON_PIO, PIO_PULLUP);
    pio_config_set (RADIO_SW1, PIO_PULLUP);
    pio_config_set (RADIO_SW2, PIO_PULLUP);
    pio_config_set (LEDTAPE_PIO, PIO_OUTPUT_LOW);
    pio_config_set (RADIO_POWER_ENABLE_PIO, PIO_OUTPUT_LOW);
    delay_ms(10);

    // Init LED tape
    leds = ledbuffer_init (LEDTAPE_PIO, NUM_LEDS);
    if (leds == NULL) {
        panic (LED_ERROR_PIO, 5);
    }

    #ifdef FULL_MODE
    // Enable radio regulator if present.
    pio_config_set (RADIO_POWER_ENABLE_PIO, PIO_OUTPUT_HIGH);
    delay_ms (100);

    // Set Radio Channel
    nrf24_cfg.channel = set_radio_channel();

    // Initialise the TWI (I2C) bus for the ADXL345
    adxl345_twi = twi_init (&adxl345_twi_cfg);

    delay_ms(100);

    if (! adxl345_twi)
        panic (LED_ERROR_PIO, 1);

    // Initialise the ADXL345
    adxl345 = adxl345_init (adxl345_twi, ADXL345_ADDRESS);

    delay_ms(100);

    if (! adxl345)
        panic (LED_ERROR_PIO, 2);

    // Radio INIT
    nrf = nrf24_init (&nrf24_cfg);
    if (! nrf)
        panic (LED_ERROR_PIO, 3);
    
    #endif /* FULL_MODE */

    // Battery voltage monitoring init
    batt_adc = adc_init (&batt_adc_cfg);
    if (! batt_adc)
        panic (LED_ERROR_PIO, 4);
    
    
    

    // Initialize the buzzer PWM pin (e.g., PA17)
    cfg.pio = BUZZER_PWM;
    buzzer_pwm = pwm_init(&cfg);

    pwm_channels_start(pwm_channel_mask(buzzer_pwm));

    pacer_init (PACER_RATE);

    bool blockrx = 0;
    uint16_t sleep_delay = 0;

    uint32_t countrx = 0; 
    uint32_t counttx = 0; 
    uint32_t rxcycle = CYCLE_RATE / 100; // RATE / HZ 
    uint32_t txcycle = CYCLE_RATE / 20; // RATE / HZ 

    while (1)
    {
        #ifdef FULL_MODE
        char buffertx[RADIO_PAYLOAD_SIZE];
        char bufferrx[RADIO_PAYLOAD_SIZE];
        uint8_t bytesrx = 0;
        #endif /* FULL_MODE */

        /* Wait until next clock tick.  */
        pacer_wait ();
        
        ticks++;
        if (ticks < PACER_RATE / CYCLE_RATE)
            continue;
        ticks = 0;
        
        #ifdef FULL_MODE
        /* Read in the accelerometer data.  */
        if (counttx >= txcycle) {
            if (! adxl345_is_ready (adxl345))
            {
                count++;
                //printf ("Waiting for accelerometer to be ready... %d\n", count);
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
                    {
                        //pio_output_set (LED_ERROR_PIO, LED_ACTIVE);
                        ACK = 0;
                    }    
                    else
                    {
                        //pio_output_set (LED_ERROR_PIO, !LED_ACTIVE);
                        ACK = 1;
                    }
                    

                    //printf ("x: %5d  y: %5d  z: %5d\n", accel[0], accel[1], accel[2]);
                    //printf("ACK:%d\n", ACK);
                    //printf ("Throttle: %5d  Steering: %5d\n", throttle, steering);
                    pio_output_toggle (LED_STATUS_PIO);
                    //printf("Channel: %d\n", nrf24_cfg.channel);
                    blockrx = 1;
                }
                else
                {
                    //printf ("ERROR: failed to read acceleration\n");
                }
            }
            counttx = 0;
            
        } else {
            counttx += 1;
        }

        if (countrx >= rxcycle) {
            if (blockrx == 0) {
                //printf ("lOOP%d\r\n", 1);
                bytesrx = nrf24_read (nrf, bufferrx, RADIO_PAYLOAD_SIZE);
                //nrf24_listen(nrf);
                if (bytesrx != 0)
                {
                    bufferrx[bytesrx] = 0;
                    printf ("Bumper %s\r\n", bufferrx);
                    if (strcmp(bufferrx, "1\r\n") == 0) {
                        //pwm_duty_set(buzzer_pwm, PWM_DUTY_DIVISOR(PWM_FREQ_HZ, BUZZER_DUTY));
                        printf("ON\n");
                        playNote();
                        nrf24_read (nrf, bufferrx, RADIO_PAYLOAD_SIZE);
                        nrf24_read (nrf, bufferrx, RADIO_PAYLOAD_SIZE);
                        nrf24_read (nrf, bufferrx, RADIO_PAYLOAD_SIZE);
                        blockrx = 1;
                    } else {
                        pwm_duty_set(buzzer_pwm, PWM_DUTY_DIVISOR(PWM_FREQ_HZ, 0));
                        printf("OFF\n");
                    }
                    //pio_output_toggle (LED_ERROR_PIO);
                    counttx = txcycle / 2;
                }
                countrx = 0;
                
            } else {
                blockrx = 0;
            }
        } else {
            countrx += 1;
        }
        #endif /* FULL_MODE */

        #ifdef FULL_MODE
        if (sleep_delay > 1000) {
            if (!pio_input_get(BUTTON_PIO)) 
                sleep_mode(adxl345_twi, adxl345, nrf, batt_adc, buzzer_pwm);
        } else {
            sleep_delay++;
            //mcu_reset();
        }
        #else
        if (sleep_delay > 1000) {
            if (!pio_input_get(BUTTON_PIO)) {
                // Shutdown PWM
                pwm_stop (buzzer_pwm);
                pwm_shutdown();

                // Shutdown USB port
                usb_cdc_shutdown ();

                // Shutdown LEDtape
                ledstrip_onecolour(0,0,0);
                pio_output_set(LEDTAPE_PIO, 0);


                pio_output_set (LED_STATUS_PIO, LED_ACTIVE);
                pio_output_set (LED_ERROR_PIO, !LED_ACTIVE);
                delay_ms(2000);
                pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);
                delay_ms(100);
                pio_output_set (LED_STATUS_PIO, LED_ACTIVE);
                delay_ms(100);
                pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);
                delay_ms(100);
                pio_output_set (LED_STATUS_PIO, LED_ACTIVE);
                delay_ms(500);
                pio_output_set (LED_STATUS_PIO, !LED_ACTIVE);

                mcu_sleep(&sleep_cfg);
                mcu_reset();
            }
        } else {
            sleep_delay++;
            //mcu_reset();
        }
        #endif /* FULL_MODE */

        low_voltage = check_low_voltage_and_flash(batt_adc, 1);
        //printf("Low: %d\n", low_voltage);

        //LED strip
        //ledstrip_flickercolour(10);
        //ledstrip_onecolour();
        ledstrip_rainbow(20, 0.05); 

        //playNote_tick(10);


    }
}
