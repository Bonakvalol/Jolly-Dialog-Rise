#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/ledc.h"

// GPIO pins — adjust to your wiring
#define SERVO_FL_GPIO  3
#define SERVO_FR_GPIO  4
#define SERVO_BL_GPIO  5
#define SERVO_BR_GPIO  6

// LEDC channels, one per servo
#define SERVO_FL_CH    LEDC_CHANNEL_0
#define SERVO_FR_CH    LEDC_CHANNEL_1
#define SERVO_BL_CH    LEDC_CHANNEL_2
#define SERVO_BR_CH    LEDC_CHANNEL_3

// MG90S PWM configuration
#define SERVO_MIN_US       500
#define SERVO_MAX_US       2500
#define SERVO_FREQ_HZ      50

// Mechanical limits (degrees)
#define SERVO_MIN_DEG      0
#define SERVO_MAX_DEG      180
#define SERVO_NEUTRAL      90

// Movement limits relative to neutral
#define SERVO_NORMAL_SPAN  45  // 45–135°
#define SERVO_EXT_SPAN     80  // 10–170°
#define SERVO_FULL_SPAN    90  // 0–180°

// Animation positions
#define SIT_REAR_DEG       20
#define FLOOR_FOLD         56
#define SERVO_FORWARD      60
#define SERVO_BACK         120

void servo_init(void);
void servo_set_angle(ledc_channel_t channel, int degrees);
void servo_all_neutral(void);
bool servo_neutral_pwm(void);

typedef enum {
    MOTION_RUNNING,
    MOTION_FROZEN,
    MOTION_STOPPED
} motion_state_t;

void servo_motion_begin(void);
void servo_request_stop(void);
void servo_request_freeze(void);
void servo_motion_recover(void);

bool servo_motion_stopped(void);
bool servo_motion_checkpoint(void);
bool servo_motion_wait(int ms);

uint32_t servo_motion_clock(void);

// Animations
void anim_good_boy(void);
void anim_sit_down(void);
void anim_lie_down(void);
void anim_stretch(void);
void anim_walk(void);
void anim_dance(void);
void anim_wave(void);
void anim_scratch(void);
void anim_swim(void);
void anim_bow(void);
void anim_disco_step(bool right);
void anim_love(void);
void anim_cute(void);
void anim_wake(void);
void anim_show_scratch(void);
void anim_angry(void);
void anim_back(void);
void anim_pushups(void);
void anim_shake(void);
void anim_sneak(void);
void anim_dig(void);
void anim_rock(void);
void anim_turn(void);
void anim_ripple(void);
void anim_lie_side(void);
void anim_play_dead(void);