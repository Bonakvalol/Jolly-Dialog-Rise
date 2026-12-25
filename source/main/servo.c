#include "servo.h"
#include <stdatomic.h>
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct
{
    int fl, fr, bl, br;
} legs_t;

static legs_t cur = {SERVO_NEUTRAL, SERVO_NEUTRAL, SERVO_NEUTRAL, SERVO_NEUTRAL};

_Static_assert(SERVO_MIN_DEG == 0 && SERVO_MAX_DEG == 180 && SERVO_NEUTRAL == 90, "Servo geometry");
_Static_assert(SERVO_NORMAL_SPAN > 0 && SERVO_NORMAL_SPAN <= SERVO_EXT_SPAN && SERVO_EXT_SPAN <= SERVO_FULL_SPAN && SERVO_FULL_SPAN <= 90, "Servo spans");
_Static_assert(FLOOR_FOLD > SERVO_NORMAL_SPAN && FLOOR_FOLD <= SERVO_EXT_SPAN, "Floor range");

static int bounded(int degrees, int span)
{
    if (span < 0) span = 0;
    if (span > SERVO_FULL_SPAN) span = SERVO_FULL_SPAN;
    if (degrees < 90 - span) return 90 - span;
    if (degrees > 90 + span) return 90 + span;
    return degrees;
}

static uint32_t angle_to_duty(int degrees)
{
    degrees = bounded(degrees, SERVO_FULL_SPAN);
    int pulse_us = SERVO_MIN_US + (degrees * (SERVO_MAX_US - SERVO_MIN_US)) / 180;
    return (uint32_t)((pulse_us * 16383) / 20000);
}

static void write_angle(ledc_channel_t channel, int degrees, int span)
{
    int angle = bounded(degrees, span);
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, angle_to_duty(angle)));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, channel));
}

static atomic_int motion_state = MOTION_RUNNING;
static bool recovering;
static TickType_t paused_ticks;

void servo_motion_begin(void)
{
    atomic_store(&motion_state, MOTION_RUNNING);
}

void servo_request_stop(void)
{
    atomic_store(&motion_state, MOTION_STOPPED);
}

void servo_request_freeze(void)
{
    int expected = MOTION_RUNNING;
    atomic_compare_exchange_strong(&motion_state, &expected, MOTION_FROZEN);
}

bool servo_motion_stopped(void)
{
    return atomic_load(&motion_state) == MOTION_STOPPED;
}

bool servo_motion_checkpoint(void)
{
    if (recovering) return true;
    if (atomic_load(&motion_state) == MOTION_FROZEN) {
        TickType_t start = xTaskGetTickCount();
        TickType_t hold = pdMS_TO_TICKS(5000);
        while (atomic_load(&motion_state) == MOTION_FROZEN && xTaskGetTickCount() - start < hold) {
            vTaskDelay(1);
        }
        paused_ticks += xTaskGetTickCount() - start;
        int expected = MOTION_FROZEN;
        atomic_compare_exchange_strong(&motion_state, &expected, MOTION_RUNNING);
    }
    return !servo_motion_stopped();
}

uint32_t servo_motion_clock(void)
{
    return (uint32_t)(xTaskGetTickCount() - paused_ticks);
}

bool servo_motion_wait(int ms)
{
    TickType_t remaining = pdMS_TO_TICKS(ms);
    while (remaining) {
        if (!servo_motion_checkpoint()) return false;
        TickType_t slice = pdMS_TO_TICKS(20);
        if (!slice) slice = 1;
        if (slice > remaining) slice = remaining;
        vTaskDelay(slice);
        remaining -= slice;
    }
    return servo_motion_checkpoint();
}

static void delay_ms(int ms) { (void)servo_motion_wait(ms); }

static void interpolate(legs_t to, int duration_ms, int span)
{
    if (!servo_motion_checkpoint()) return;
    to = (legs_t){bounded(to.fl, span), bounded(to.fr, span), bounded(to.bl, span), bounded(to.br, span)};
    legs_t from = cur;
    int steps = duration_ms > 0 ? (duration_ms + 19) / 20 : 1;
    const int delta[4] = {to.fl-from.fl, to.fr-from.fr, to.bl-from.bl, to.br-from.br};
    for (int j = 0; j < 4; ++j) {
        int travel = delta[j] < 0 ? -delta[j] : delta[j];
        int minimum = (travel + 1) / 2;
        if (steps < minimum) steps = minimum;
    }
    for (int i = 1; i <= steps; ++i) {
        if (!servo_motion_checkpoint()) return;
        float t = (float)i / steps;
        float e = t * t * (3.0f - 2.0f * t);
        cur = (legs_t){from.fl + (int)(delta[0] * e), from.fr + (int)(delta[1] * e), from.bl + (int)(delta[2] * e), from.br + (int)(delta[3] * e)};
        write_angle(SERVO_FL_CH, cur.fl, SERVO_FULL_SPAN);
        write_angle(SERVO_FR_CH, 180 - cur.fr, SERVO_FULL_SPAN);
        write_angle(SERVO_BL_CH, 180 - cur.bl, SERVO_FULL_SPAN);
        write_angle(SERVO_BR_CH, cur.br, SERVO_FULL_SPAN);
        delay_ms(20);
    }
}

void servo_motion_recover(void)
{
    recovering = true;
    interpolate((legs_t){90, 90, 90, 90}, 1000, SERVO_FULL_SPAN);
    recovering = false;
}

static void ease_to(legs_t to, int ms)
{
    interpolate(to, ms, SERVO_NORMAL_SPAN);
}

static void floor_to(legs_t to, int ms)
{
    interpolate(to, ms, FLOOR_FOLD);
}

static void reset_to_neutral(void)
{
    legs_t neutral = {90, 90, 90, 90};
    ease_to(neutral, 500);
    delay_ms(160);
}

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
    write_angle(channel, degrees, SERVO_NORMAL_SPAN);
}

void servo_all_neutral(void)
{
    const ledc_channel_t channels[] = {SERVO_FL_CH, SERVO_BR_CH, SERVO_FR_CH, SERVO_BL_CH};
    const int pins[] = {SERVO_FL_GPIO, SERVO_BR_GPIO, SERVO_FR_GPIO, SERVO_BL_GPIO};
    for (int i = 0; i < 4; ++i) {
        servo_set_angle(channels[i], SERVO_NEUTRAL);
        vTaskDelay(pdMS_TO_TICKS(180));
        uint32_t duty = ledc_get_duty(LEDC_LOW_SPEED_MODE, channels[i]);
        ESP_LOGI("Jolly", "GPIO%d neutral PWM duty=%u", pins[i], (unsigned)duty);
        ESP_ERROR_CHECK(duty == angle_to_duty(SERVO_NEUTRAL) ? ESP_OK : ESP_FAIL);
    }
    cur = (legs_t){SERVO_NEUTRAL, SERVO_NEUTRAL, SERVO_NEUTRAL, SERVO_NEUTRAL};
    ESP_LOGI("Jolly", "Neutral hold 90 deg | PWM %u Hz", (unsigned)ledc_get_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0));
}

void anim_good_boy(void) 
{
    static const legs_t poses[] = {
        {90, 90, 82,  98},
        {90, 90, 100, 80},
        {90, 90, 78, 102},
        {90, 90, 102, 78},
        {90, 90, 80, 100},
        {90, 90, 98,  82},
        {90, 90, 85,  95},
        {90, 90, 95,  85},
        {90, 90, 90,  90},
    };

    ESP_LOGI("Jolly", "GOOD BOY");
    for (size_t i = 0; i < sizeof(poses) / sizeof(poses[0]); ++i) {
        ease_to(poses[i], 180);
    }
    delay_ms(360);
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

enum {
    SIT_FRONT = SERVO_NEUTRAL, SIT_SPAN  = SERVO_EXT_SPAN
};

_Static_assert(
    SIT_REAR_DEG >= SERVO_NEUTRAL - SIT_SPAN && SIT_REAR_DEG <= SERVO_NEUTRAL + SIT_SPAN, "Invalid sitting angle"
);

static const legs_t seated = {
    SIT_FRONT, SIT_FRONT, SIT_REAR_DEG, SIT_REAR_DEG
};

static void sit_start(void)
{
    static const legs_t neutral = {90, 90, 90, 90};
    static const legs_t prepare = {90, 90, 30, 30};

    ESP_LOGI("Jolly", "SIT | front=%d rear=%d", SIT_FRONT, SIT_REAR_DEG);
    interpolate(neutral, 600, SIT_SPAN);
    interpolate(prepare, 700, SIT_SPAN);
    interpolate(seated,  840, SIT_SPAN);
    delay_ms(400);
}

static void sit_finish(void)
{
    static const legs_t neutral = {90, 90, 90, 90};
    ESP_LOGI("Jolly", "RISE");
    interpolate(neutral, 800, SIT_SPAN);
    delay_ms(600);
}

void anim_sit_down(void)
{
    sit_start();
    delay_ms(1000);
    sit_finish();
}

void anim_wake(void)
{
    interpolate((legs_t){160, 90, 90, 90}, 500, SERVO_EXT_SPAN);
    delay_ms(300);
    interpolate((legs_t){90, 90, 90, 90}, 500, SERVO_EXT_SPAN);
    delay_ms(150);
    interpolate((legs_t){90, 160, 90, 90}, 500, SERVO_EXT_SPAN);
    delay_ms(300);
    interpolate((legs_t){90, 90, 90, 90}, 500, SERVO_EXT_SPAN);
    delay_ms(200);
}

void anim_wave(void)
{
    interpolate((legs_t){90, 90, 90, 90}, 600, SERVO_EXT_SPAN);
    interpolate((legs_t){170, 90, 90, 90}, 800, SERVO_EXT_SPAN);
    delay_ms(1000);
    interpolate((legs_t){90, 90, 90, 90}, 800, SERVO_EXT_SPAN);
    delay_ms(500);
}

void anim_scratch(void)
{
    enum { LOW = 150, HIGH = 170, SPAN = SERVO_EXT_SPAN };

    _Static_assert(
        LOW >= SERVO_NEUTRAL - SPAN && LOW < HIGH && HIGH <= SERVO_NEUTRAL + SPAN,
        "Scratch range"
    );

    interpolate((legs_t){90, 90, 90, 90}, 600, SPAN);
    interpolate((legs_t){SIT_FRONT, SIT_FRONT, 30, LOW}, 700, SPAN);
    interpolate((legs_t){SIT_FRONT, SIT_FRONT, SIT_REAR_DEG, HIGH}, 840, SPAN);
    delay_ms(400);
    delay_ms(200);

    for (int i = 0; i < 5; ++i) {
        interpolate((legs_t){SIT_FRONT, SIT_FRONT, SIT_REAR_DEG, LOW}, 240, SPAN);
        interpolate((legs_t){SIT_FRONT, SIT_FRONT, SIT_REAR_DEG, HIGH}, 240, SPAN);
    }

    interpolate(seated, 840, SPAN);
    delay_ms(500);
    sit_finish();
}

static void settle(void)
{
    ease_to((legs_t){90, 90, 90, 90}, 500);
    delay_ms(360);
}

static const legs_t lying = {132, 132, 48, 48};

static void lie_flat(void)
{
    ease_to((legs_t){105, 105, 75, 75}, 560);
    ease_to(lying, 880);
}

static void rise_from_floor(void)
{
    ease_to((legs_t){112, 112, 68, 68}, 840);
    ease_to((legs_t){98, 98, 82, 82}, 640);
    settle();
}

void anim_show_scratch(void)
{
    ease_to((legs_t){83, 83, 95, 98}, 450);
    ease_to((legs_t){83, 83, 95, 120}, 440);
    for (int i = 0; i < 4; i++) {
        ease_to((legs_t){83, 83, 95, 103}, 220);
        ease_to((legs_t){83, 83, 95, 123}, 220);
    }
    ease_to((legs_t){85, 85, 95, 105}, 400);
    settle();
}

void anim_swim(void)
{
    static const legs_t flat  = {170, 170, 10, 10};
    static const legs_t left  = {155, 170, 10, 25};
    static const legs_t right = {170, 155, 25, 10};
    static const legs_t both  = {150, 150, 30, 30};
    static const int timing[] = {180, 220, 200};

    ESP_LOGI("Jolly", "SWIM");

    ease_to((legs_t){114, 114, 66, 66}, 500);
    ease_to((legs_t){135, 135, 45, 45}, 500);
    interpolate(flat, 600, SERVO_EXT_SPAN);
    delay_ms(500);

    for (int pass = 0; pass < 2; ++pass) {
        const legs_t first  = pass ? right : left;
        const legs_t second = pass ? left : right;

        for (int i = 0; i < 3; ++i) {
            interpolate(first, 200, SERVO_EXT_SPAN);
            interpolate(second, timing[i], SERVO_EXT_SPAN);
        }

        interpolate(flat, 180, SERVO_EXT_SPAN);

        for (int i = 0; i < 2; ++i) {
            interpolate(both, 240, SERVO_EXT_SPAN);
            interpolate(flat, 240, SERVO_EXT_SPAN);
        }

        interpolate(first, 200, SERVO_EXT_SPAN);
        interpolate(second, 200, SERVO_EXT_SPAN);
        interpolate(flat, 380, SERVO_EXT_SPAN);
        delay_ms(pass ? 300 : 140);
    }

    interpolate((legs_t){90, 90, 10, 10}, 800, SERVO_EXT_SPAN);
    delay_ms(240);
    interpolate((legs_t){90, 90, 90, 90}, 800, SERVO_EXT_SPAN);
    delay_ms(500);
}

void anim_cute(void)
{
    static const legs_t rest  = {45, 45, 45, 45};
    static const legs_t left  = {60, 45, 45, 60};
    static const legs_t right = {45, 60, 60, 45};

    ESP_LOGI("Jolly", "CUTE");

    ease_to((legs_t){66, 66, 66, 66}, 920);
    ease_to(rest, 1000);
    delay_ms(400);

    for (int i = 0; i < 6; ++i) {
        ease_to(left, 180);
        ease_to(rest, 180);
        ease_to(right, 180);
        ease_to(rest, 180);
    }

    delay_ms(300);
    ease_to((legs_t){66, 66, 66, 66}, 1140);
    ease_to((legs_t){82, 82, 82, 82}, 800);
    settle();
}

void anim_bow(void)
{
    static const legs_t bow     = {150, 150, 90, 90};
    static const legs_t neutral = { 90,  90, 90, 90};
    ESP_LOGI("Jolly", "BOW");
    interpolate(bow, 640, SERVO_EXT_SPAN);
    delay_ms(1000);
    interpolate(neutral, 920, SERVO_EXT_SPAN);
    delay_ms(360);
}

void anim_lie_down(void)
{
    const int front = 90 + FLOOR_FOLD, rear = 90 - FLOOR_FOLD;
    lie_flat();
    floor_to((legs_t){front, front, rear, rear}, 600);
    delay_ms(1000);
    floor_to(lying, 360);
    rise_from_floor();
}

void anim_stretch(void)
{
    ease_to((legs_t){130, 130, 90, 90}, 1000);
    delay_ms(600);
    ease_to((legs_t){90, 90, 90, 90}, 800);
    delay_ms(300);
    ease_to((legs_t){90, 90, 50, 50}, 1000);
    delay_ms(600);
    ease_to((legs_t){90, 90, 90, 90}, 800);
    delay_ms(360);
}

void anim_walk(void)
{
    reset_to_neutral();

    legs_t stance = {100, 100, 80, 80};
    ease_to(stance, 600);
    delay_ms(300);
    for (int i = 0; i < 8; ++i) {
        int rear = i == 0 ? 80 : 106;
        ease_to((legs_t){118, 118, rear, rear}, 440);
        ease_to((legs_t){118, 118, 66, 66}, 400);
        delay_ms(80);
        ease_to((legs_t){74, 74, 66, 66}, 440);
        ease_to((legs_t){74, 74, 106, 106}, 400);
        delay_ms(80);
    }
    ease_to(stance, 480);
    settle();
}

void anim_dance(void)
{
    reset_to_neutral();

    static const legs_t left  = {70, 110, 70, 110};
    static const legs_t right = {110, 70, 110, 70};
    static const legs_t forward = {115, 115, 115, 115};
    static const legs_t backward = {65, 65, 65, 65};
    static const legs_t neutral = {90, 90, 90, 90};

    for (int i = 0; i < 3; ++i) {
        ease_to(left, 600);
        ease_to(right, 600);
    }
    ease_to(neutral, 400);

    for (int i = 0; i < 3; ++i) {
        ease_to(forward, 600);
        ease_to(backward, 600);
    }
    ease_to(neutral, 500);

    for (int i = 0; i < 3; ++i) {
        ease_to(left, 400);
        ease_to(forward, 400);
        ease_to(right, 400);
        ease_to(backward, 400);
    }
    ease_to(neutral, 500);
    delay_ms(300);

    lie_flat();
    delay_ms(800);

    for (int i = 0; i < 5; ++i) {
        ease_to((legs_t){122, 132, 48, 58}, 260);
        delay_ms(40);
        ease_to((legs_t){132, 122, 58, 48}, 260);
        delay_ms(40);
    }
    ease_to(lying, 300);
    delay_ms(400);
    rise_from_floor();
}

void anim_disco_step(bool right)
{
    if (right) {
        ease_to((legs_t){82, 102, 80, 98}, 120);
    } else {
        ease_to((legs_t){102, 82, 98, 80}, 120);
    }
    ease_to((legs_t){90, 90, 90, 90}, 160);
}

void anim_love(void)
{
    static const int wag[] = {-8, 10, -12, 12, -10, 8, -5, 5, 0};
    for (size_t i = 0; i < sizeof(wag) / sizeof(wag[0]); ++i) {
        ease_to((legs_t){90 + wag[i], 90 - wag[i], 90, 90}, 160);
    }
    delay_ms(120);
    for (size_t i = 0; i < sizeof(wag) / sizeof(wag[0]); ++i) {
        ease_to((legs_t){90, 90, 90 + wag[i], 90 - wag[i]}, 160);
    }
    delay_ms(120);
    for (size_t i = 0; i < sizeof(wag) / sizeof(wag[0]); ++i) {
        ease_to((legs_t){90 + wag[i], 90 - wag[i], 90, 90}, 160);
        ease_to((legs_t){90, 90, 90 + wag[i], 90 - wag[i]}, 160);
    }
    delay_ms(360);
}

void anim_angry(void)
{
    static const struct { legs_t pose; int ms; } steps[] = {
        {{110,  90, 90, 90}, 40},
        {{ 90, 110, 90, 90}, 40},
        {{110,  90, 90, 90}, 40},
        {{ 90, 110, 90, 90}, 40},
        {{110,  90, 90, 90}, 40},
        {{ 90, 110, 90, 90}, 40},
        {{110,  90, 90, 90}, 40},
        {{ 90, 110, 90, 90}, 40},
        {{110,  90, 90, 90}, 40},
        {{ 90, 110, 90, 90}, 40},
        {{110,  90, 90, 90}, 40},
        {{ 90, 110, 90, 90}, 40},
        {{110,  90, 90, 90}, 40},
        {{ 90,  90, 90, 90}, 200},
    };

    for (int i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        ease_to(steps[i].pose, steps[i].ms);
    }
}

void anim_back(void)
{
    reset_to_neutral();

    legs_t stance = {100, 100, 80, 80};
    ease_to(stance, 600);
    delay_ms(300);

    for (int i = 0; i < 8; ++i) {
        ease_to((legs_t){74, 74, 106, 106}, 400);
        ease_to((legs_t){74, 74, 66, 66}, 400);
        delay_ms(80);
        ease_to((legs_t){118, 118, 66, 66}, 440);
        ease_to((legs_t){118, 118, 106, 106}, 400);
        delay_ms(80);
    }

    ease_to(stance, 480);
    settle();
}

void anim_pushups(void)
{
    reset_to_neutral();
    static const struct { legs_t pose; int ms; } steps[] = {
        {{170, 170, 90, 90}, 1200},
        {{100, 100, 90, 90}, 400},
        {{170, 170, 90, 90}, 1200},
        {{100, 100, 90, 90}, 400},
        {{170, 170, 90, 90}, 1200},
        {{100, 100, 90, 90}, 400},
        {{170, 170, 90, 90}, 1200},
        {{100, 100, 90, 90}, 400},
        {{170, 170, 90, 90}, 1200},
        {{ 90,  90, 90, 90}, 400},
    };

    for (int i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        interpolate(steps[i].pose, steps[i].ms, SERVO_EXT_SPAN);
    }
}

void anim_shake(void)
{
    static const struct { legs_t pose; int ms; } steps[] = {
        {{100,  90, 100,  90}, 40},
        {{ 90, 100,  90, 100}, 40},
        {{100,  90, 100,  90}, 40},
        {{ 90, 100,  90, 100}, 40},
        {{100,  90, 100,  90}, 40},
        {{ 90, 100,  90, 100}, 40},
        {{100,  90, 100,  90}, 40},
        {{ 90, 100,  90, 100}, 40},
        {{ 90,  90,  90,  90}, 200},
    };

    for (int i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        ease_to(steps[i].pose, steps[i].ms);
    }
}

void anim_sneak(void)
{
    reset_to_neutral();
    static const legs_t stance = {110, 110, 70, 70};
    ease_to(stance, 1000);
    delay_ms(500);

    for (int i = 0; i < 6; ++i) {
        ease_to((legs_t){120, 120, 70, 70}, 700);
        ease_to((legs_t){120, 120, 60, 60}, 600);
        delay_ms(200);

        ease_to((legs_t){95, 95, 60, 60}, 700);
        ease_to((legs_t){95, 95, 85, 85}, 600);
        delay_ms(300);
    }
    ease_to(stance, 600);
    settle();
}

void anim_dig(void)
{
    enum { FRONT = 150, BACK = 60, SPAN = SERVO_EXT_SPAN };
    const legs_t neutral = {90, 90, 90, 90};
    const legs_t stance = {120, 120, 90, 90};
    interpolate(neutral, 500, SPAN);
    interpolate(stance, 700, SPAN);
    delay_ms(300);

    for (int i = 0; i < 6; ++i) {
        interpolate((legs_t){FRONT, 120, 90, 90}, 300, SPAN);
        interpolate((legs_t){BACK, 120, 90, 90}, 200, SPAN);
        interpolate((legs_t){120, FRONT, 90, 90}, 300, SPAN);
        interpolate((legs_t){120, BACK, 90, 90}, 200, SPAN);
    }
    interpolate(stance, 400, SPAN);
    interpolate(neutral, 800, SPAN);
    delay_ms(360);
}

void anim_rock(void)
{
    const legs_t neutral = {90, 90, 90, 90};
    const int angles[] = {105, 75, 120, 60, 105, 90};

    ease_to(neutral, 500);

    for (size_t i = 0; i < sizeof(angles) / sizeof(angles[0]); ++i) {
        const int angle = angles[i];
        ease_to((legs_t){90, angle, 90, angle}, 500);
    }

    for (size_t i = 0; i < sizeof(angles) / sizeof(angles[0]); ++i) {
        const int angle = angles[i];
        ease_to((legs_t){angle, 90, angle, 90}, 500);
    }

    ease_to(neutral, 600);
    delay_ms(360);
}

void anim_turn(void)
{
    const legs_t neutral = {90, 90, 90, 90};

    ease_to(neutral, 500);

    for (int i = 0; i < 6; ++i) {
        ease_to((legs_t){118, 90, 118, 90}, 400);
        ease_to((legs_t){62, 90, 62, 90}, 400);
        ease_to(neutral, 300);

        ease_to((legs_t){90, 62, 90, 62}, 400);
        ease_to((legs_t){90, 118, 90, 118}, 400);
        ease_to(neutral, 300);
    }

    delay_ms(360);
}

void anim_ripple(void)
{
    const legs_t neutral = {90, 90, 90, 90};
    const legs_t wave[] = {
        {120, 105, 90, 90},
        {105, 120, 90, 90},
        {90, 105, 90, 120},
        {90, 90, 105, 120},
        {90, 90, 120, 105},
        {105, 90, 120, 90},
        {120, 90, 105, 90}
    };

    ease_to(neutral, 500);

    for (int cycle = 0; cycle < 4; ++cycle) {
        for (size_t i = 0; i < sizeof(wave) / sizeof(wave[0]); ++i)
            ease_to(wave[i], 250);
    }

    ease_to(neutral, 600);
    delay_ms(360);
}

void anim_lie_side(void)
{
    enum { SPAN = SERVO_EXT_SPAN };

    const legs_t neutral = {90, 90, 90, 90};
    const legs_t prepare = {120, 90, 60, 90};
    const legs_t side = {170, 90, 10, 90};

    interpolate(neutral, 600, SPAN);
    interpolate(prepare, 800, SPAN);
    interpolate(side, 1200, SPAN);
    delay_ms(2000);

    interpolate(prepare, 1200, SPAN);
    interpolate(neutral, 1000, SPAN);
    delay_ms(500);
}

void anim_play_dead(void)
{
    enum { SPAN = SERVO_FULL_SPAN };

    const legs_t neutral = {90, 90, 90, 90};
    const legs_t flat = {180, 180, 0, 0};

    interpolate(neutral, 500, SPAN);
    interpolate(flat, 600, SPAN);
    delay_ms(5000);

    interpolate((legs_t){135, 135, 45, 45}, 1000, SPAN);
    interpolate(neutral, 1200, SPAN);
    delay_ms(360);
}