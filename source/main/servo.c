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

_Static_assert(FLOOR_FOLD > 45 && FLOOR_FOLD <= 60, "Floor range");

static int bounded(int degrees, int span)
{
    if (degrees < 90 - span) return 90 - span;
    if (degrees > 90 + span) return 90 + span;
    return degrees;
}

static uint32_t angle_to_duty(int degrees)
{
    int pulse_us = SERVO_MIN_US + (degrees * (SERVO_MAX_US - SERVO_MIN_US)) / 180;
    return (uint32_t)((pulse_us * 16383) / 20000);
}

static void write_angle(ledc_channel_t channel, int degrees, int span)
{
    int angle = bounded(degrees, span);
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, angle_to_duty(angle)));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, channel));
}

static void delay_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

// One target per 50 Hz PWM frame. Smoothstep has a maximum slope of 1.5.
static void interpolate(legs_t to, int duration_ms, int span)
{
    to = (legs_t){bounded(to.fl, span), bounded(to.fr, span), bounded(to.bl, span), bounded(to.br, span)};
    legs_t from = cur;
    int steps = (duration_ms + 19) / 20;
    const int delta[4] = {to.fl-from.fl, to.fr-from.fr, to.bl-from.bl, to.br-from.br};
    for (int j = 0; j < 4; ++j) {
        int travel = delta[j] < 0 ? -delta[j] : delta[j];
        int minimum = (travel + 1) / 2;
        if (steps < minimum) steps = minimum;
    }
    for (int i = 1; i <= steps; ++i) {
        float t = (float)i / steps;
        float e = t * t * (3.0f - 2.0f * t);
        cur = (legs_t){from.fl + (int)(delta[0] * e), from.fr + (int)(delta[1] * e),
                       from.bl + (int)(delta[2] * e), from.br + (int)(delta[3] * e)};
        write_angle(SERVO_FL_CH, cur.fl, span);
        write_angle(SERVO_FR_CH, 180 - cur.fr, span);
        write_angle(SERVO_BL_CH, 180 - cur.bl, span);
        write_angle(SERVO_BR_CH, cur.br, span);
        // Never issue a burst of missed frames after a scheduler delay.
        delay_ms(20);
    }
}

static void ease_to(legs_t to, int ms)
{
    interpolate(to, ms, 45);
}

// Only lie down and swim use the additional range, including their return.
static void floor_to(legs_t to, int ms)
{
    interpolate(to, ms, FLOOR_FOLD);
}

// Start from the last commanded angles.
static void reset_to_neutral(void)
{
    legs_t neutral = {90, 90, 90, 90};
    ease_to(neutral, 500);
    delay_ms(160);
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
    write_angle(channel, degrees, 45);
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
// Angles in order FL, FR, BL, BR. Mirroring is handled by set_fr and set_bl.
// ---------------------------------------------------------------------------

void anim_good_boy(void)// идеал 
{
    const int wag[] = {-8, 10, -12, 12, -10, 8, -5, 5, 0};
    for (int i = 0; i < (int)(sizeof(wag) / sizeof(wag[0])); ++i) {
        ease_to((legs_t){90, 90, 90 + wag[i], 90 - wag[i]}, 180);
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

enum { SIT_FRONT = 110 };
_Static_assert(SIT_REAR_DEG > 115 && SIT_REAR_DEG <= 135, "Seat range");
static const legs_t seated = {SIT_FRONT, SIT_FRONT, SIT_REAR_DEG, SIT_REAR_DEG};

static void sit_start(void)
{
    ease_to((legs_t){102, 102, 96, 96}, 800);
    ease_to((legs_t){SIT_FRONT, SIT_FRONT, 110, 110}, 1160);
    ease_to(seated, 1640);
    ESP_LOGI("Jolly", "SIT | front %d rear %d", SIT_FRONT, SIT_REAR_DEG);
    delay_ms(400);
}

static void sit_finish(void)
{
    // Let the rear pair catch up before straightening all four legs.
    ESP_LOGI("Jolly", "RISE | rear to level, then all four");
    ease_to((legs_t){SIT_FRONT, SIT_FRONT, SIT_FRONT, SIT_FRONT}, 1260);
    delay_ms(240);
    ease_to((legs_t){90, 90, 90, 90}, 1900);
    delay_ms(1000);
}

void anim_sit_down(void)
{
    sit_start();
    delay_ms(1600);
    sit_finish();
}

void anim_wave(void)
{
    sit_start();
    ease_to((legs_t){132, SIT_FRONT, SIT_REAR_DEG, SIT_REAR_DEG}, 740);
    delay_ms(1060);
    ease_to(seated, 860);
    delay_ms(500);
    sit_finish();
}

void anim_scratch(void)
{
    enum { LOW = 146, HIGH = 160, SPAN = HIGH - 90 };
    _Static_assert(LOW > SIT_REAR_DEG && LOW < HIGH && HIGH <= 160, "Scratch range");
    sit_start();
    interpolate((legs_t){SIT_FRONT, SIT_FRONT, SIT_REAR_DEG, HIGH}, 820, SPAN);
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

void anim_hello(void)
{
    ease_to((legs_t){90, 82, 96, 96}, 300);
    ease_to((legs_t){56, 82, 96, 96}, 440);
    for (int i = 0; i < 2; i++) {
        ease_to((legs_t){74, 82, 96, 96}, 200);
        ease_to((legs_t){56, 82, 96, 96}, 200);
    }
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

// Angles are measured from standing, positive towards the tail.
// Electrical mirroring is already done by set_fr() and set_bl().
enum { SWIM_FOLD = 45, FLUTTER = 15, REAR_SIGN = -1 };
_Static_assert(SWIM_FOLD <= 45 && SWIM_FOLD > FLUTTER, "Swim range");

static legs_t swim_pose(int left_diagonal, int right_diagonal)
{
    return (legs_t){
        90 - left_diagonal, 90 - right_diagonal,
        90 + REAR_SIGN * right_diagonal, 90 + REAR_SIGN * left_diagonal
    };
}

static void swim_lower(void)
{
    ease_to(swim_pose(24, 24), 920);
    ease_to(swim_pose(SWIM_FOLD, SWIM_FOLD), 1000);
}

static void swim_rise(void)
{
    ease_to(swim_pose(24, 24), 1140);
    ease_to(swim_pose(8, 8), 800);
    settle();
}

void anim_cute(void) // идеал 
{
    ESP_LOGI("Jolly", "CUTE | fold=%d rear=%d kick=%d", SWIM_FOLD, REAR_SIGN, FLUTTER);
    const int rest = SWIM_FOLD;
    const int kick = rest - FLUTTER;
    swim_lower();
    delay_ms(400);
    for (int i = 0; i < 6; ++i) {
        ease_to(swim_pose(kick, rest), 180);
        ease_to(swim_pose(rest, rest), 180);
        ease_to(swim_pose(rest, kick), 180);
        ease_to(swim_pose(rest, rest), 180);
    }
    delay_ms(300);
    swim_rise();
}

void anim_swim(void) // идеал 
{
    enum { FOLD = 80, FRONT = 90 + FOLD, REAR = 90 - FOLD };
    const legs_t flat = {FRONT, FRONT, REAR, REAR};
    // Offsets from the stretched pose, ordered FL, FR, BL, BR.
    static const struct { legs_t kick; int ms; } strokes[] = {
        {{15,  0,  0, 15}, 200},
    {{ 0, 15, 15,  0}, 180},
    {{15,  0,  0, 15}, 200},
    {{ 0, 15, 15,  0}, 220},
    {{15,  0,  0, 15}, 200},
    {{ 0, 15, 15,  0}, 200},
    {{ 0,  0,  0,  0}, 180},
    {{20, 20, 20, 20}, 240},
    {{ 0,  0,  0,  0}, 240},
    {{20, 20, 20, 20}, 240},
    {{ 0,  0,  0,  0}, 240},
    {{15,  0,  0, 15}, 200},
    {{ 0, 15, 15,  0}, 200},
    {{ 0,  0,  0,  0}, 180},
    };

    ESP_LOGI("Jolly", "SWIM | front forward | front first");
    ease_to((legs_t){114, 114, 66, 66}, 500);
    ease_to((legs_t){135, 135, 45, 45}, 500);
    interpolate(flat, 600, FOLD);
    delay_ms(500);
    for (int pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < sizeof(strokes) / sizeof(strokes[0]); ++i) {
            legs_t k = strokes[i].kick;
            if (pass) k = (legs_t){k.fr, k.fl, k.br, k.bl};
            interpolate((legs_t){FRONT-k.fl, FRONT-k.fr, REAR+k.bl, REAR+k.br},
                        strokes[i].ms, FOLD);
        }
        interpolate(flat, 200, FOLD);
        delay_ms(pass ? 300 : 140); 
    }

    // Keep the hind legs folded until both front legs are vertical.
    interpolate((legs_t){90, 90, REAR, REAR}, 800, FOLD);
    delay_ms(240);
    interpolate((legs_t){90, 90, 90, 90}, 800, FOLD);
    delay_ms(500);
}

void anim_bow(void)
{
    ESP_LOGI("Jolly", "BOW | front 135 rear 90");
    ease_to((legs_t){135, 135, 90, 90}, 640);
    delay_ms(1000);
    ease_to((legs_t){90, 90, 90, 90}, 920);
    delay_ms(360);
}

void anim_lie_down(void)
{
    const int front = 90 + FLOOR_FOLD, rear = 90 - FLOOR_FOLD;
    lie_flat();
    floor_to((legs_t){front, front, rear, rear}, 1040);
    delay_ms(2000);
    floor_to(lying, 1200);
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

void anim_walk(void)// идеал 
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

void anim_dance(void)// идеал 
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
    legs_t lean_forward = {110, 110, 110, 110};
    legs_t lean_back = {70, 70, 70, 70};

    ease_to(lean_forward, 600);
    delay_ms(300);
    ease_to(lean_back, 600);
    delay_ms(300);
    ease_to(lean_forward, 500);
    delay_ms(200);
    ease_to(lean_back, 500);
    delay_ms(200);
    ease_to(lean_forward, 400);
    delay_ms(160);
    ease_to(lean_back, 400);
    delay_ms(160);

    ease_to((legs_t){90, 90, 90, 90}, 500);
    delay_ms(300);

    lie_flat();
    delay_ms(800);
    for (int i = 0; i < 5; i++) {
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
    const int wag[] = {-8, 10, -12, 12, -10, 8, -5, 5, 0};
    for (int part = 0; part < 3; ++part) {
        for (int i = 0; i < (int)(sizeof(wag) / sizeof(wag[0])); ++i) {
            int front = part == 1 ? 0 : wag[i];
            int back = part == 1 ? wag[i] : 0;
            ease_to((legs_t){90 + front, 90 - front, 90 + back, 90 - back}, 160);
        }
        delay_ms(120);
    }
    delay_ms(240);
}
