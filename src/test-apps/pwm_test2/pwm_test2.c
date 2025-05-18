#include "pio.h"
#include "delay.h"
#include "pwm.h"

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

int main(void)
{
    pio_config_set(LED_STATUS_PIO, PIO_OUTPUT_LOW);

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

    while (1)
    {

        delay_ms(500); 
    }

    return 0;
}
