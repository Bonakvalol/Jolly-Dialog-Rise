#include "servo.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct
{
    int fl, fr, bl, br;
} legs_t;

static legs_t cur = {90, 90, 90, 90};

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------

static int limit_angle(int degrees)
{
    if (degrees < 45) return 45;
    if (degrees > 135) return 135;
    return degrees;
}

static uint32_t angle_to_duty(int degrees)
{
    int pulse_us = SERVO_MIN_US + (degrees * (SERVO_MAX_US - SERVO_MIN_US)) / 180;
    return (uint32_t)((pulse_us * 16383) / 20000);
}

static void set_fl(int deg)
{
    cur.fl = deg;
    servo_set_angle(SERVO_FL_CH, deg);
}
static void set_fr(int deg)
{
    cur.fr = deg;
    servo_set_angle(SERVO_FR_CH, 180 - deg);
}
static void set_bl(int deg)
{
    cur.bl = deg;
    servo_set_angle(SERVO_BL_CH, 180 - deg);
}
static void set_br(int deg)
{
    cur.br = deg;
    servo_set_angle(SERVO_BR_CH, deg);
}

static void delay_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

// ---------------------------------------------------------------------------
// ease_to — reads cur automatically as starting point
// ---------------------------------------------------------------------------
static void ease_to(legs_t to, int duration_ms)
{
    to = (legs_t){limit_angle(to.fl), limit_angle(to.fr), limit_angle(to.bl), limit_angle(to.br)};
    legs_t from = cur;
    int steps = duration_ms / 20;
    if (steps < 1) steps = 1;
    TickType_t tick = xTaskGetTickCount();
    TickType_t total = pdMS_TO_TICKS(duration_ms);
    for (int i = 1; i <= steps; i++)
    {
        float t = (float)i / steps;
        float e = t * t * (3.0f - 2.0f * t);
        set_fl(from.fl + (int)((to.fl - from.fl) * e));
        set_fr(from.fr + (int)((to.fr - from.fr) * e));
        set_bl(from.bl + (int)((to.bl - from.bl) * e));
        set_br(from.br + (int)((to.br - from.br) * e));
        vTaskDelayUntil(&tick, total * i / steps - total * (i - 1) / steps);
    }
}

// Safe reset — always called before every animation
// Start from the last commanded angles.
static void reset_to_neutral(void)
{
    legs_t neutral = {90, 90, 90, 90};
    ease_to(neutral, 500);
    delay_ms(150);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void servo_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_14_BIT,
        .freq_hz = SERVO_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t channels[4] = {
        {.gpio_num = SERVO_FL_GPIO, .channel = SERVO_FL_CH},
        {.gpio_num = SERVO_FR_GPIO, .channel = SERVO_FR_CH},
        {.gpio_num = SERVO_BL_GPIO, .channel = SERVO_BL_CH},
        {.gpio_num = SERVO_BR_GPIO, .channel = SERVO_BR_CH},
    };
    for (int i = 0; i < 4; i++)
    {
        channels[i].speed_mode = LEDC_LOW_SPEED_MODE;
        channels[i].timer_sel = LEDC_TIMER_0;
        channels[i].intr_type = LEDC_INTR_DISABLE;
        channels[i].duty = 0;
        channels[i].hpoint = 0;
        ESP_ERROR_CHECK(ledc_channel_config(&channels[i]));
    }
}

void servo_set_angle(ledc_channel_t channel, int degrees)
{
    degrees = limit_angle(degrees);
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, angle_to_duty(degrees)));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, channel));
}

void servo_all_neutral(void)
{
    const ledc_channel_t channels[] = {SERVO_FL_CH, SERVO_BR_CH, SERVO_FR_CH, SERVO_BL_CH};
    const int pins[] = {SERVO_FL_GPIO, SERVO_BR_GPIO, SERVO_FR_GPIO, SERVO_BL_GPIO};
    for (int i = 0; i < 4; ++i) {
        servo_set_angle(channels[i], SERVO_NEUTRAL);
        delay_ms(180);
        uint32_t duty = ledc_get_duty(LEDC_LOW_SPEED_MODE, channels[i]);
        ESP_LOGI("Jolly", "GPIO%d neutral PWM duty=%u", pins[i], (unsigned)duty);
        ESP_ERROR_CHECK(duty == angle_to_duty(SERVO_NEUTRAL) ? ESP_OK : ESP_FAIL);
    }
    ESP_LOGI("Jolly", "Neutral hold 90 deg | PWM %u Hz",
             (unsigned)ledc_get_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0));
}

// ---------------------------------------------------------------------------
// Animations — each starts with reset_to_neutral() for safe transitions
// Edit legs_t structs to tune angles: {FL, FR, BL, BR}, 90 = straight down
// lower = forward sweep, higher = backward sweep
// ---------------------------------------------------------------------------

void anim_good_boy(void)
{
    reset_to_neutral();

    // Wag: BL+BR alternate phase, amplitude builds then decays
    int wag_angles[] = {75, 105, 70, 110, 75, 105, 82, 98, 90};
    int wag_times[] = {120, 120, 110, 110, 100, 100, 90, 90, 80};
    int n = sizeof(wag_angles) / sizeof(wag_angles[0]);

    for (int i = 0; i < n; i++)
    {
        set_bl(wag_angles[i]);
        set_br(180 - wag_angles[i]);
        delay_ms(wag_times[i]);
    }

    ease_to((legs_t){90, 90, 90, 90}, 300);
    delay_ms(100);
}

bool servo_neutral_pwm(void)
{
    const ledc_channel_t channels[] = {SERVO_FL_CH, SERVO_FR_CH, SERVO_BL_CH, SERVO_BR_CH};
    for (int i = 0; i < 4; ++i) {
        if (ledc_get_duty(LEDC_LOW_SPEED_MODE, channels[i]) != angle_to_duty(SERVO_NEUTRAL))
            return false;
    }
    return true;
}

void anim_sit_down(void)
{
    reset_to_neutral();
    ease_to((legs_t){82, 82, 90, 90}, 400);
    ease_to((legs_t){86, 86, 105, 105}, 600);
    ease_to((legs_t){90, 90, 115, 115}, 500);
    ESP_LOGI("Jolly", "SIT | rear 115 deg");
    delay_ms(2000);

    ESP_LOGI("Jolly", "RISE | staged return");
    ease_to((legs_t){82, 82, 115, 115}, 400);
    ease_to((legs_t){82, 82, 103, 103}, 600);
    ease_to((legs_t){85, 85, 90, 90}, 650);
    ease_to((legs_t){90, 90, 90, 90}, 450);
    delay_ms(1000);
}

void anim_lie_down(void)
{
    reset_to_neutral();

    legs_t front = {60, 60, 90, 90};       // front sweeps forward first
    legs_t all_down = {80, 80, 60, 60};    // rear follows
    legs_t overshoot = {120, 120, 50, 50}; // brief overshoot
    legs_t settled = {135, 135, 45, 45};     // flat — edit if too extreme

    ease_to(front, 500);
    delay_ms(150);
    ease_to(all_down, 500);
    delay_ms(100);
    ease_to(overshoot, 200);
    delay_ms(80);
    ease_to(settled, 600);
    delay_ms(300);
    delay_ms(2000);
    reset_to_neutral();
}

void anim_stretch(void)
{
    reset_to_neutral();

    // Phase 1: front legs slowly reach forward (low angle = forward)
    legs_t front_stretch = {135, 135, 90, 90};
    ease_to(front_stretch, 1000); // very slow, deliberate reach
    delay_ms(600);                // hold and feel the stretch

    // Phase 2: slowly return front to neutral
    ease_to((legs_t){90, 90, 90, 90}, 800);
    delay_ms(300);

    // Phase 3: transition — rear legs slowly push back (high angle = backward)
    legs_t rear_stretch = {90, 90, 45, 45};
    ease_to(rear_stretch, 1000); // slow rear push
    delay_ms(600);               // hold

    // Phase 4: slowly return to neutral
    ease_to((legs_t){90, 90, 90, 90}, 800);
    delay_ms(200);

}

void anim_walk(void)
{
    reset_to_neutral();

    // Stance: slight forward lean ready to walk
    legs_t stance = {100, 100, 80, 80};
    ease_to(stance, 600);
    delay_ms(300);

    int cycles = 8;

    for (int i = 0; i < cycles; i++)
    {
        // Phase A: front pair sweeps forward, rear pair pushes back
        legs_t phase_a_front = {130, 130, 80, 80}; // front moves first
        legs_t phase_a_full = {130, 130, 60, 60};  // rear follows
        ease_to(phase_a_front, 250);
        ease_to(phase_a_full, 250);
        delay_ms(80);

        // Phase B: front pair pushes back, rear pair sweeps forward
        legs_t phase_b_front = {70, 70, 60, 60};  // front moves first
        legs_t phase_b_full = {70, 70, 110, 110}; // rear follows
        ease_to(phase_b_front, 250);
        ease_to(phase_b_full, 250);
        delay_ms(80);
    }

    ease_to(stance, 400);
    ease_to((legs_t){90, 90, 90, 90}, 500);
    delay_ms(200);
}

void anim_dance(void)
{
    reset_to_neutral();

    // --- Move 1: Swagger — diagonal dip, sets the rhythm ---
    legs_t swagger_a = {60, 90, 90, 60};
    legs_t swagger_b = {90, 60, 60, 90};

    for (int i = 0; i < 4; i++)
    {
        ease_to(swagger_a, 350);
        delay_ms(100);
        ease_to(swagger_b, 350);
        delay_ms(100);
    }

    ease_to((legs_t){90, 90, 90, 90}, 400);
    delay_ms(200);

    // --- Move 2: Forward lean — all legs sweep back, bot tips nose down ---
    legs_t lean_forward = {120, 120, 120, 120};
    legs_t lean_back = {60, 60, 60, 60};

    ease_to(lean_forward, 600);
    delay_ms(300);
    ease_to(lean_back, 600);
    delay_ms(300);
    ease_to(lean_forward, 500);
    delay_ms(200);
    ease_to(lean_back, 500);
    delay_ms(200);
    ease_to(lean_forward, 400);
    delay_ms(150);
    ease_to(lean_back, 400);
    delay_ms(150);

    ease_to((legs_t){90, 90, 90, 90}, 500);
    delay_ms(300);

    // --- Move 3: Lie down ---
    legs_t front = {60, 60, 90, 90};
    legs_t all_down = {80, 80, 60, 60};
    legs_t flat = {135, 135, 45, 45};

    ease_to(front, 500);
    delay_ms(150);
    ease_to(all_down, 500);
    delay_ms(100);
    ease_to(flat, 700);
    delay_ms(800); // dramatic hold

    // --- Move 4: Floor shimmy — small leg wiggles while lying flat ---
    // Front legs tap side to side, rear legs pulse
    legs_t shimmy_a = {125, 135, 45, 55};
    legs_t shimmy_b = {135, 125, 55, 45};

    for (int i = 0; i < 5; i++)
    {
        ease_to(shimmy_a, 250);
        delay_ms(50);
        ease_to(shimmy_b, 250);
        delay_ms(50);
    }

    ease_to(flat, 300);
    delay_ms(400); // pause before getting up

    // --- Move 5: Get back up ---
    ease_to(all_down, 600);
    delay_ms(150);
    ease_to(front, 600);
    delay_ms(150);
    ease_to((legs_t){90, 90, 90, 90}, 600);
    delay_ms(300);

}