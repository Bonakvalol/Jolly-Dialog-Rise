#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/usb_serial_jtag.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_board_init.h"
#include "speech_commands_action.h"
#include "model_path.h"
#include "esp_mn_speech_commands.h"
#include <string.h>
#include <stdatomic.h>
#include "esp_random.h"
#include "servo.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "driver/gpio.h"

#define JOLLY_LED GPIO_NUM_21

static void light(bool on)
{
    ESP_ERROR_CHECK(gpio_set_level(JOLLY_LED, on ? 0 : 1));
}

static void start_light(void)
{
    ESP_ERROR_CHECK(gpio_reset_pin(JOLLY_LED));
    ESP_ERROR_CHECK(gpio_set_direction(JOLLY_LED, GPIO_MODE_OUTPUT));
    for (int i = 0; i < 3; ++i) {
        light(true);
        vTaskDelay(pdMS_TO_TICKS(160));
        light(false);
        vTaskDelay(pdMS_TO_TICKS(140));
    }
    ESP_LOGI("Jolly", "USER_LED GPIO21 boot test complete");
}

static SemaphoreHandle_t motion_available;
static SemaphoreHandle_t motion_control;

enum {
    CMD_GOOD_BOY, CMD_SIT_DOWN, CMD_LIE_DOWN, CMD_STRETCH, CMD_WALK, CMD_DANCE,
    CMD_BYE, CMD_WAVE, CMD_SCRATCH, CMD_SWIM, CMD_BOW, CMD_NAME,
    CMD_SHOW, CMD_NAME_SHOW, CMD_STOP, CMD_DISCO, CMD_LOVE, CMD_CUTE, CMD_WAKE, 
    CMD_ANGRY, CMD_BACK, CMD_PUSHUPS, CMD_SHAKE, CMD_SNEAK, CMD_REPEAT, CMD_SURPRISE, CMD_RELAX, CMD_FREEZE,
    CMD_DIG, CMD_ROCK, CMD_TURN, CMD_RIPPLE, CMD_LIE_SIDE, CMD_PLAY_DEAD,
    CMD_COUNT,
};

typedef struct {
    const char *name;
    void (*move)(void);
} command_t;

static void run_show(void);
static void run_disco(void);
static atomic_bool cancel_sequence;
static atomic_bool pending_show;
static atomic_bool greeting_motion;

static const command_t commands[CMD_COUNT] = {
    [CMD_GOOD_BOY] = {"Good boy / Молодец", anim_good_boy}, //1
    [CMD_SIT_DOWN] = {"Sit down / Сидеть", anim_sit_down}, 
    [CMD_LIE_DOWN] = {"Lie down / Лежать", anim_lie_down},
    [CMD_STRETCH] = {"Stretch / Потянись", anim_stretch}, 
    [CMD_WALK] = {"Come here / Ко мне", anim_walk}, 
    [CMD_DANCE] = {"Dance / Танцуй", anim_dance}, 
    [CMD_BYE] = {"Bye Jolly / Пока", NULL}, 
    [CMD_WAVE] = {"Wave / Лапу", anim_wave}, 
    [CMD_SCRATCH] = {"Scratch / Почешись", anim_scratch}, 
    [CMD_SWIM] = {"Swim / Плыви", anim_swim}, //10
    [CMD_BOW] = {"Bow / Поклон", anim_bow},  
    [CMD_SHOW] = {"Show time / Покажи, что умеешь", run_show}, 
    [CMD_NAME_SHOW] = {"Джолик, покажи, что умеешь", NULL}, 
    [CMD_FREEZE] = {"Freeze / Замри", NULL},
    [CMD_STOP] = {"Stop / Стоп", NULL}, 
    [CMD_DISCO] = {"Disco / Дискотека", run_disco}, 
    [CMD_CUTE] = {"Cute Jolly / Милый Джоулик", anim_cute},
    [CMD_LOVE] = {"I love you / Люблю тебя", anim_love}, 
    [CMD_WAKE] = {"Wake / Пробуждение", anim_wake}, 
    [CMD_ANGRY] = {"Angry / Злись", anim_angry}, //20
    [CMD_BACK] = {"Go back / Назад", anim_back},
    [CMD_PUSHUPS] = {"Push-ups / Отжимайся", anim_pushups}, 
    [CMD_SHAKE] = {"Shake / Отряхнись", anim_shake},
    [CMD_SNEAK] = {"Sneak / Подкрадись", anim_sneak},
    [CMD_REPEAT] = {"Repeat / Повтори", NULL},
    [CMD_SURPRISE] = {"Surprise me / Удиви меня", NULL},
    [CMD_RELAX] = {"Relax / Отдыхай", NULL}, 
    [CMD_DIG] = {"Dig / Копай", anim_dig}, 
    [CMD_ROCK] = {"Rock / Качайся", anim_rock}, 
    [CMD_TURN] = {"Turn / Повернись", anim_turn}, // 30
    [CMD_RIPPLE] = {"Ripple / Волна", anim_ripple}, 
    [CMD_LIE_SIDE] = {"Lie on your side / Ляг на бок", anim_lie_side}, 
    [CMD_PLAY_DEAD] = {"Play dead / Умри", anim_play_dead}, // 33
};

static const struct { int id; const char *sounds; } vocabulary[] = {
    {CMD_GOOD_BOY, CONFIG_EN_SPEECH_COMMAND_ID0}, {CMD_GOOD_BOY, "McLcDfTS"}, {CMD_GOOD_BOY, "MnLnDfTS"}, {CMD_GOOD_BOY, "McLnDfTS"}, // Good boy / Молодец
    {CMD_SIT_DOWN, CONFIG_EN_SPEECH_COMMAND_ID1}, {CMD_SIT_DOWN, "SgDfT"}, {CMD_SIT_DOWN, "SmDfT"}, {CMD_SIT_DOWN, "SgDeT"}, // Sit down / Сидеть
    {CMD_LIE_DOWN, CONFIG_EN_SPEECH_COMMAND_ID2}, {CMD_LIE_DOWN, "LgrnT"}, {CMD_LIE_DOWN, "LmrnT"}, {CMD_LIE_DOWN, "LgrbT"}, // Lie down / Лежать
    {CMD_STRETCH, CONFIG_EN_SPEECH_COMMAND_ID3}, {CMD_STRETCH, "PcTgNmS"}, {CMD_STRETCH, "PcTYcNmS"}, // Stretch / Потянись
    {CMD_WALK, CONFIG_EN_SPEECH_COMMAND_ID4}, {CMD_WALK, "Kc MNf"}, {CMD_WALK, "Kb MNf"}, {CMD_WALK, "Kc MNe"}, // Come here / Ко мне
    {CMD_DANCE, CONFIG_EN_SPEECH_COMMAND_ID5}, {CMD_DANCE, "TnNTSoY"}, {CMD_DANCE, "TcNTSoY"}, {CMD_DANCE, "TnNTSo"}, // Dance / Танцуй
    {CMD_BYE, "Bi qnLm"}, {CMD_BYE, "Bi qbLm"}, {CMD_BYE, "PcKn"}, {CMD_BYE, "PKn"}, {CMD_BYE, "PcKa"}, {CMD_BYE, "PaKn"}, {CMD_BYE, "PcKn qnLgK"}, {CMD_BYE, "PcKn qbLgK"}, // Bye Jolly / Пока
    {CMD_WAVE, "WdV"}, {CMD_WAVE, "LnPo"}, {CMD_WAVE, "LbPo"}, {CMD_WAVE, "PcMnsm"}, // Wave / Лапу / Махни
    {CMD_SCRATCH, "SKRap"}, {CMD_SCRATCH, "PcpgsmS"}, {CMD_SCRATCH, "PcpmsmS"}, // Scratch / Почешись
    {CMD_SWIM, "SWgM"}, {CMD_SWIM, "PLgVm"}, {CMD_SWIM, "PLcVm"}, // Swim / Плыви
    {CMD_BOW, "Bt"}, {CMD_BOW, "PcKLbN"}, {CMD_BOW, "PcKLnN"}, {CMD_BOW, "PcKLeN"}, // Bow / Поклон
    {CMD_NAME, "hi qnLm"}, {CMD_NAME, "hi qbLm"}, {CMD_NAME, "hi qeLm"}, {CMD_NAME, "qnLgK"}, {CMD_NAME, "qbLgK"}, {CMD_NAME, "PRgVfT qnLgK"}, {CMD_NAME, "PRgVfT qbLgK"}, {CMD_NAME, "PRmVfT qnLgK"}, {CMD_NAME, "PRgVeT qbLgK"}, // Hi Jolly / Привет, Джолик
    {CMD_SHOW, "sb TiM"}, {CMD_SHOW, "sb Mm"}, {CMD_SHOW, "PcKnrg sb"}, {CMD_SHOW, "PcKnrg sTb oMfYs"}, {CMD_SHOW, "PcKnrg sTb oMfs"}, {CMD_SHOW, "PcKcrg sTb oMfYs"}, {CMD_SHOW, "PcKcrg sTe oMfs"}, {CMD_SHOW, "PcKnrg sTn oMfcs"}, // Show time / Покажи, что умеешь
    {CMD_NAME_SHOW, "qnLgK PcKnrg sTb oMfYs"}, {CMD_NAME_SHOW, "qbLgK PcKnrg sTn oMfcs"}, {CMD_NAME_SHOW, "qnLgK PcKcrg sTe oMfs"}, {CMD_NAME_SHOW, "qbLgK PcKnrg sTb oMfs"}, // Джолик, покажи, что умеешь
    {CMD_DISCO, "DgSKb"}, {CMD_DISCO, "DmSKb"}, {CMD_DISCO, "DgSKcTfKc"}, {CMD_DISCO, "DmSKnTfKn"}, {CMD_DISCO, "DgSKbTfKn"}, {CMD_DISCO, "DgSKcTeKn"}, // Disco / Дискотека
    {CMD_LOVE, "i LcV Yo"}, {CMD_LOVE, "LcV Yo"}, {CMD_LOVE, "LYoBLYo TgBYn"}, {CMD_LOVE, "LoBLYo TmBYn"}, {CMD_LOVE, "LoBLo TmBn"}, {CMD_LOVE, "LYoBLo TgBa"}, {CMD_LOVE, "LYoBLYo TmBYn"}, // I love you / Люблю тебя
    {CMD_CUTE, "KYoT qnLm"}, {CMD_CUTE, "KYoT qbLm"}, {CMD_CUTE, "MmLmY qbLgK"}, {CMD_CUTE, "MmLmY qnLgK"}, {CMD_CUTE, "MmLcY qbLgK"}, // Cute Jolly / Милый Джоулик
    {CMD_STOP, "STnP"}, {CMD_STOP, "STbP"}, {CMD_STOP, "STeP"}, {CMD_STOP, "STaP"}, {CMD_STOP, "HbLT"}, // Stop / Halt / Стоп
    {CMD_FREEZE, "FRmZ"}, {CMD_FREEZE, "FRgZ"}, {CMD_FREEZE, "ZnMRm"}, {CMD_FREEZE, "ZcMRm"}, {CMD_FREEZE, "ZnMRg"}, {CMD_FREEZE, "PbZ"}, // Freeze / Замри
    {CMD_ANGRY, "aNGRm"}, {CMD_ANGRY, "ZLgS"}, {CMD_ANGRY, "ZLmS"}, {CMD_ANGRY, "ZLgSmS"}, // Angry / Злись
    {CMD_BACK, "Gb BaK"}, {CMD_BACK, "NnZnD"}, {CMD_BACK, "NcZnT"}, // Go back / Назад
    {CMD_PUSHUPS, "PoS cPS"}, {CMD_PUSHUPS, "cTqgMnYSn"}, {CMD_PUSHUPS, "cTqmMnYSn"}, {CMD_PUSHUPS, "cTqgMcYSn"}, {CMD_PUSHUPS, "cTqgMnYSc"}, // Push-ups / Отжимайся
    {CMD_SHAKE, "sdK"}, {CMD_SHAKE, "cTRgXNmS"}, {CMD_SHAKE, "cTRnXNmS"}, {CMD_SHAKE, "cTRgsNmS"}, {CMD_SHAKE, "cTRnsNmS"}, {CMD_SHAKE, "aTRgXNmS"}, // Shake / Отряхнись
    {CMD_SNEAK, "SNmK"}, {CMD_SNEAK, "SNgK"}, {CMD_SNEAK, "PcTKRnDmS"}, {CMD_SNEAK, "PcTKRcDgS"}, // Sneak / Подкрадись
    {CMD_REPEAT, "RgPmT"}, {CMD_REPEAT, "RmPmT"}, {CMD_REPEAT, "PcFTcRm"}, {CMD_REPEAT, "PcVTcRm"}, // Repeat / Повтори
    {CMD_SURPRISE, "ScRPriZ Mm"}, {CMD_SURPRISE, "ScRPriZ Me"}, {CMD_SURPRISE, "oDgVm MgNn"}, {CMD_SURPRISE, "oDmVm MmNn"}, // Surprise me / Удиви меня
    {CMD_RELAX, "RmLaKS"}, {CMD_RELAX, "RgLaKS"}, {CMD_RELAX, "cTDgXi"}, {CMD_RELAX, "cTDmXi"}, {CMD_RELAX, "cTDgXnY"}, {CMD_RELAX, "cTDmXnY"}, {CMD_RELAX, "aTDgXnY"}, // Relax / Отдыхай, // Relax / Отдыхай
    {CMD_DIG, "DgG"}, {CMD_DIG, "DmG"}, {CMD_DIG, "KcPi"}, {CMD_DIG, "KnPi"}, {CMD_DIG, "KbPnY"}, {CMD_DIG, "KcPni"}, // Dig / Копай
    {CMD_ROCK, "RnK"}, {CMD_ROCK, "RbK"}, {CMD_ROCK, "KcpaYSn"}, {CMD_ROCK, "KnpaiSn"}, {CMD_ROCK, "KcpaiSc"}, {CMD_ROCK, "KbpaiSn"}, {CMD_ROCK, "KcpaYSa"}, // Rock / Качайся
    {CMD_TURN, "TcRN"}, {CMD_TURN, "TfRN"}, {CMD_TURN, "PcVfRNmS"}, {CMD_TURN, "PcVmRNmS"}, {CMD_TURN, "PaVfRNmS"}, {CMD_TURN, "PcVeRNmS"}, // Turn / Повернись
    {CMD_RIPPLE, "RgPL"}, {CMD_RIPPLE, "RmPL"}, {CMD_RIPPLE, "VcLNn"}, {CMD_RIPPLE, "VbLNn"}, {CMD_RIPPLE, "VcLNa"}, // Ripple / Волна
    {CMD_LIE_SIDE, "Li nN YcR SiD"}, {CMD_LIE_SIDE, "Li nN YbR SiD"}, {CMD_LIE_SIDE, "Lna Nn BnK"}, {CMD_LIE_SIDE, "Lga Nc BbK"}, // Lie on your side / Ляг на бок
    {CMD_PLAY_DEAD, "PLd DfD"}, {CMD_PLAY_DEAD, "PLd DgD"}, {CMD_PLAY_DEAD, "oMRm"}, {CMD_PLAY_DEAD, "oMRg"}, {CMD_PLAY_DEAD, "uMRm"}, // Play dead / Умри

};

#define SHOW_LENGTH 4

static const int tricks[] = {
    CMD_BOW, CMD_CUTE, CMD_LOVE, CMD_SCRATCH,
    CMD_LIE_DOWN, CMD_SIT_DOWN, CMD_STRETCH, CMD_SWIM
};

#define TRICK_COUNT (sizeof(tricks) / sizeof(tricks[0]))
_Static_assert(TRICK_COUNT >= SHOW_LENGTH && TRICK_COUNT >= 3, "Show pool too small");

static void plan_show(int *order, int previous_first, int previous_last)
{
    int pool[TRICK_COUNT];
    memcpy(pool, tricks, sizeof(pool));
    for (int i = 0; i < SHOW_LENGTH; ++i) {
        int choices[TRICK_COUNT];
        int n = 0;
        for (int j = i; j < TRICK_COUNT; ++j) {
            if (i == 0 && (pool[j] == previous_first || pool[j] == previous_last)) continue;
            choices[n++] = j;
        }
        int j = choices[esp_random() % n];
        order[i] = pool[j];
        pool[j] = pool[i];
    }
}

static void check_show_plans(void)
{
    int first = -1, last = CMD_WAVE;
    for (int sample = 0; sample < 128; ++sample) {
        int plan[SHOW_LENGTH];
        plan_show(plan, first, last);
        ESP_ERROR_CHECK(plan[0] != first && plan[0] != last ? ESP_OK : ESP_FAIL);
        for (int i = 0; i < SHOW_LENGTH; ++i) {
            int id = plan[i];
            ESP_ERROR_CHECK(id >= 0 && id < CMD_COUNT && id != CMD_SHOW && id != CMD_WALK && commands[id].move ? ESP_OK : ESP_FAIL);
            for (int j = 0; j < i; ++j)
            ESP_ERROR_CHECK(plan[j] != id ? ESP_OK : ESP_FAIL);
        }
        first = plan[0];
        last = plan[SHOW_LENGTH - 1];
    }
    ESP_LOGI("Jolly", "SHOW | 128 plans OK | 4 distinct tricks | no walk");
}

static atomic_int last_motion = -1;
static atomic_bool relax_active = false;

static int select_relax(void)
{
    static const int moves[] = {
        CMD_GOOD_BOY, CMD_SIT_DOWN, CMD_LIE_DOWN, CMD_STRETCH, CMD_WAVE,
        CMD_SCRATCH, CMD_SWIM, CMD_BOW, CMD_CUTE, CMD_LOVE, CMD_SHAKE
    };
    const int previous = atomic_load(&last_motion);
    int pool[sizeof(moves) / sizeof(moves[0])];
    size_t count = 0;
    for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); ++i) {
        if (moves[i] != previous)
        pool[count++] = moves[i];
    }
    return pool[esp_random() % count];
}

static int select_surprise(void)
{
    const int previous = atomic_load(&last_motion);
    int pool[TRICK_COUNT];
    size_t count = 0;
    for (size_t i = 0; i < TRICK_COUNT; ++i) {
        if (tricks[i] != previous) pool[count++] = tricks[i];
    }
    return pool[esp_random() % count];
}

static void run_show(void)
{
    static int last_first = -1;
    int plan[SHOW_LENGTH];
    plan_show(plan, last_first, last_motion);
    for (int i = 0; i < SHOW_LENGTH; ++i) {
        if (!servo_motion_checkpoint() || atomic_load(&cancel_sequence))
        break;
        const int id = plan[i];
        if (i == 0)
        last_first = id;
        ESP_LOGI("Jolly", "SHOW step=%d/%d id=%d %s", i + 1, SHOW_LENGTH, id, commands[id].name);
        commands[id].move();
        if (!servo_motion_wait(40))
        break;
        if (!servo_neutral_pwm()) {
            ESP_LOGW("Jolly", "SHOW ended: check neutral PWM");
            return;
        }
        if (atomic_load(&cancel_sequence) || servo_motion_stopped())
        break;
        last_motion = id;
        if (i + 1 != SHOW_LENGTH) {
            if (!servo_motion_wait(400))
            break;
        }
    }
    if (atomic_load(&cancel_sequence))
    ESP_LOGI("Jolly", "SHOW cancelled");
}

enum { FRAME_SAMPLES = 320, DISCO_MS = 20000 };

typedef struct {
    int samples, sum, hold;
    int64_t squares, average, previous;
} beat_detector_t;

static bool beat_sample(beat_detector_t *b, int v)
{
    b->sum += v;
    b->squares += (int64_t)v * v;
    if (++b->samples < FRAME_SAMPLES) return false;
    int64_t power = (b->squares - (int64_t)b->sum * b->sum / FRAME_SAMPLES) / FRAME_SAMPLES;
    b->samples = b->sum = 0;
    b->squares = 0;
    bool attack = !b->hold && power > 15 * 15 && power * 2 > 3 * b->average && power * 4 > 5 * b->previous;
    b->average += (power - b->average) / 16;
    b->previous = power;
    if (b->hold) --b->hold;
    if (attack) b->hold = 5;  
    return attack;
}

static void check_beats(void)
{
    beat_detector_t b = {.hold = 15};
    int steady = 0, pulses = 0;
    for (int frame = 0; frame < 150; ++frame) {
        int amplitude = frame < 25 ? 0 : frame < 50 ? 50 : frame % 25 < 3 ? 400 : 12;
        for (int i = 0; i < FRAME_SAMPLES; ++i) {
            if (beat_sample(&b, 500 + ((i / 80) % 2 ? amplitude : -amplitude))) {
                if (frame < 50) ++steady;
                else ++pulses;
            }
        }
    }
    ESP_LOGI("Jolly", "DISCO test | steady onset=%d/1 | pulses=%d/4", steady, pulses);
}

static atomic_bool disco_active, beat_pending;

static void run_disco(void)
{
    int steps = 0;
    atomic_store(&beat_pending, false);
    atomic_store(&disco_active, true);
    uint32_t start = servo_motion_clock();
    while (servo_motion_checkpoint() && !atomic_load(&cancel_sequence) && servo_motion_clock() - start < pdMS_TO_TICKS(DISCO_MS - 300)) {
        if (atomic_exchange(&beat_pending, false)) {
            anim_disco_step((steps & 1) != 0);
            ++steps;
        } 
        else {
            if (!servo_motion_wait(10)) break;
        }
    }
    atomic_store(&disco_active, false);
    ESP_LOGI("Jolly", "DISCO done | steps=%d", steps);
}

static const esp_afe_sr_iface_t *afe_handle = NULL;
static volatile int task_flag = 0;
srmodel_list_t *models = NULL;

QueueHandle_t servo_cmd_queue;

void feed_Task(void *arg)
{
    esp_afe_sr_data_t *afe_data = arg;
    int audio_chunksize = afe_handle->get_feed_chunksize(afe_data);
    int nch = afe_handle->get_feed_channel_num(afe_data);
    int feed_channel = esp_get_feed_channel();
    assert(nch == feed_channel);
    int16_t *i2s_buff = malloc(audio_chunksize * sizeof(int16_t) * feed_channel);
    assert(i2s_buff);
    beat_detector_t beats = {.hold = 15};
    int samples = 0, low = INT16_MAX, high = INT16_MIN;

    while (task_flag) {
        if (esp_get_feed_data(true, i2s_buff, audio_chunksize * sizeof(int16_t) * feed_channel) != ESP_OK) {
            ESP_LOGE("Jolly", "Microphone read failed");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        bool disco = atomic_load(&disco_active);
        if (!disco) beats = (beat_detector_t){.hold = 15};
        for (int i = 0; i < audio_chunksize; ++i) {
            int v = i2s_buff[i * feed_channel];
            if (disco && beat_sample(&beats, v)) atomic_store(&beat_pending, true);
            if (v < low) low = v;
            if (v > high) high = v;
        }
        samples += audio_chunksize;
        if (samples >= 16000 * 5) {
            ESP_LOGI("Jolly", "Mic min=%d max=%d span=%d | %s", low, high, high-low, high-low < 8 ? "check microphone" : "audio active");
            samples = 0;
            low = INT16_MAX;
            high = INT16_MIN;
        }
        afe_handle->feed(afe_data, i2s_buff);
    }
    if (i2s_buff){
        free(i2s_buff);
        i2s_buff = NULL;
    }
    vTaskDelete(NULL);
}

static bool listening;
static bool motors_enabled;

static bool motion_take(void)
{
    xSemaphoreTake(motion_control, portMAX_DELAY);
    bool ok = xSemaphoreTake(motion_available, 0) == pdTRUE;
    if (ok) {
        servo_motion_begin();
        atomic_store(&cancel_sequence, false);
    }
    xSemaphoreGive(motion_control);
    return ok;
}

static void relax_Task(void *arg)
{
    TickType_t started = 0;
    TickType_t interval = 0;
    bool waiting = false;

    while (1) {
        if (!atomic_load(&relax_active)) {
            waiting = false;
        } else if (!uxSemaphoreGetCount(motion_available)) {
            waiting = false;
        } else if (!waiting) {
            started = xTaskGetTickCount();
            interval = pdMS_TO_TICKS(10000 + esp_random() % 15001);
            waiting = true;
        } else if (xTaskGetTickCount() - started >= interval) {
            xSemaphoreTake(motion_control, portMAX_DELAY);
            if (atomic_load(&relax_active) && motors_enabled && xSemaphoreTake(motion_available, 0) == pdTRUE) {
                servo_motion_begin();
                atomic_store(&cancel_sequence, false);
                int id = select_relax();
                ESP_LOGI("Jolly", "RELAX | %s", commands[id].name);
                if (xQueueSend(servo_cmd_queue, &id, 0) != pdTRUE) xSemaphoreGive(motion_available);
            }
            xSemaphoreGive(motion_control);
            waiting = false;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void motion_request(int id)
{
    xSemaphoreTake(motion_control, portMAX_DELAY);
    if (id == CMD_STOP || id == CMD_BYE) {
        atomic_store(&relax_active, false);
        pending_show = false;
        greeting_motion = false;
        atomic_store(&cancel_sequence, true);
        servo_request_stop();
    } else if (id == CMD_FREEZE && motors_enabled && !uxSemaphoreGetCount(motion_available)) {
        servo_request_freeze();
    }
    xSemaphoreGive(motion_control);
}

static TickType_t last_bye;
static bool cooldown;

// XIAO Sense has a single microphone.
#define WAKE_THRESHOLD      0.55f
#define NAME_THRESHOLD      0.85f
#define ACTION_THRESHOLD    0.00f
#define PRIORITY_THRESHOLD  0.00f

static void tune_wake(esp_afe_sr_data_t *afe)
{
    if (afe_handle->set_wakenet_threshold) {
        int ok = afe_handle->set_wakenet_threshold(afe, 1, WAKE_THRESHOLD);
        ESP_LOGI("Jolly", "WakeNet threshold %.2f result=%d", WAKE_THRESHOLD, ok);
    }
}

static void set_listening(esp_afe_sr_data_t *afe, bool enabled)
{
    listening = enabled;
    if (enabled) {
        afe_handle->disable_wakenet(afe);
        ESP_LOGI("Jolly", "LISTEN | Hi Jolly | say Bye Jolly to finish");
    } 
    else {
        last_bye = xTaskGetTickCount();
        cooldown = true;
        afe_handle->enable_wakenet(afe);
        tune_wake(afe);
        ESP_LOGI("Jolly", "IDLE | Bye Jolly | waiting for Hi Jolly");
    }
    if (!enabled) light(true);
}

static void handle_command(esp_afe_sr_data_t *afe, int id)
{
    if (id == CMD_STOP || id == CMD_FREEZE) {
        motion_request(id);
        return;
    }
    if (!listening || id < 0 || id >= CMD_COUNT || id == CMD_NAME) {
        ESP_LOGI("Jolly", "SKIP id=%d inactive or invalid", id);
        return;
    }
    if (id == CMD_BYE) {
        motion_request(id);
        set_listening(afe, false);
        return;
    }
    if (id == CMD_NAME_SHOW) id = CMD_SHOW;
    if (id == CMD_SHOW && greeting_motion && motors_enabled && !uxSemaphoreGetCount(motion_available)) {
        pending_show = true;
        ESP_LOGI("Jolly", "SHOW queued after greeting");
        return;
    }
    if (id == CMD_RELAX) {
        xSemaphoreTake(motion_control, portMAX_DELAY);
        if (motors_enabled) {
            atomic_store(&relax_active, true);
            ESP_LOGI("Jolly", "RELAX | enabled");
        }
        xSemaphoreGive(motion_control);
        return;
    }
    if (!motors_enabled || !motion_take()) {
        ESP_LOGI("Jolly", "SKIP id=%d busy or motors off", id);
        return;
    }
    if (id == CMD_REPEAT) {
        id = atomic_load(&last_motion);
        if (id < 0 || id >= CMD_COUNT || !commands[id].move) {
            xSemaphoreGive(motion_available);
            ESP_LOGI("Jolly", "REPEAT | no previous motion");
            return;
        }
        ESP_LOGI("Jolly", "REPEAT | %s", commands[id].name);
    }
    if (id == CMD_SURPRISE) {
        id = select_surprise();
        ESP_LOGI("Jolly", "SURPRISE | %s", commands[id].name);
    }
    if (!commands[id].move) {
        xSemaphoreGive(motion_available);
        return;
    }
    greeting_motion = false;
    if (id == CMD_SHOW || id == CMD_DISCO) pending_show = false;
    if (xQueueSend(servo_cmd_queue, &id, 0) != pdTRUE) {
        xSemaphoreGive(motion_available);
        ESP_LOGW("Jolly", "Command queue full");
    }
}

static void greet(esp_afe_sr_data_t *afe)
{
    if (listening || cooldown) return;
    set_listening(afe, true);
    if (motors_enabled && motion_take()) {
        int id = CMD_WAKE;
        greeting_motion = true;
        if (xQueueSend(servo_cmd_queue, &id, 0) != pdTRUE) {
            greeting_motion = false;
            xSemaphoreGive(motion_available);
        }
    }
}

static void detect_Task(void *arg)
{
    esp_afe_sr_data_t *afe = arg;
    char *mn_name = esp_srmodel_filter(models, ESP_MN_PREFIX, ESP_MN_ENGLISH);
    ESP_ERROR_CHECK(mn_name ? ESP_OK : ESP_ERR_NOT_FOUND);

    const esp_mn_iface_t *mn = esp_mn_handle_from_name(mn_name);
    ESP_ERROR_CHECK(mn ? ESP_OK : ESP_ERR_NOT_FOUND);

    model_iface_data_t *data = mn->create(mn_name, 6000);
    ESP_ERROR_CHECK(data ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(mn->get_samp_chunksize(data) == afe_handle->get_fetch_chunksize(afe) ? ESP_OK : ESP_ERR_INVALID_SIZE);
    ESP_ERROR_CHECK(esp_mn_commands_alloc(mn, data));

    int loaded = 0;

    for (size_t i = 0; i < sizeof(vocabulary) / sizeof(vocabulary[0]); ++i) {
        if (esp_mn_commands_add(vocabulary[i].id, vocabulary[i].sounds) == ESP_OK) ++loaded;
        else
            ESP_LOGE("Jolly", "Rejected phrase %s", vocabulary[i].sounds);
    }
    ESP_LOGI("Jolly", "Джолик | MultiNet5 | phrases=%d", loaded);
    ESP_ERROR_CHECK(esp_mn_commands_update() == NULL ? ESP_OK : ESP_FAIL);

    tune_wake(afe);
    esp_mn_commands_print();
    mn->print_active_speech_commands(data);

    light(true);
    ESP_LOGI("Jolly", "USER_LED GPIO21 ON");
    ESP_LOGI("Jolly", "Sit profile %d | staged rise | settle 1000 ms", SIT_REAR_DEG);
    ESP_LOGI("Jolly", "Джолик | ESP32-S3 | USB Serial/JTAG");
    ESP_LOGI("Jolly", "Ready | Hi Jolly -> commands -> Bye Jolly");
    ESP_LOGI("Jolly", "Voice | MultiNet default | audio gain 2.5");

    bool last_light = true;
    int peak = 0;
    int speech_frames = 0;
    TickType_t last_status = xTaskGetTickCount();

    while (task_flag) {
        afe_fetch_result_t *res = afe_handle->fetch(afe);

        if (!res || res->ret_value == ESP_FAIL || !res->data) {
            ESP_LOGW("Jolly", "Audio fetch failed");
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }

        for (int i = 0; i < res->data_size / sizeof(int16_t); ++i) {
            int v = abs((int)res->data[i]);
            if (v > peak) peak = v;
        }

        if (res->vad_state == VAD_SPEECH)
            ++speech_frames;

        if (xTaskGetTickCount() - last_status >= pdMS_TO_TICKS(3500)) {
            ESP_LOGI("Jolly", "ASR %s peak=%d speech_frames=%d", listening ? "LISTEN" : "IDLE", peak, speech_frames);
            peak = 0;
            speech_frames = 0;
            last_status = xTaskGetTickCount();
        }

        if (cooldown && xTaskGetTickCount() - last_bye >= pdMS_TO_TICKS(1600)) cooldown = false;
        bool wake = !listening && !cooldown && (res->wakeup_state == WAKENET_DETECTED || res->wakeup_state == WAKENET_CHANNEL_VERIFIED);

        if (wake) {
            ESP_LOGI("Jolly", "WAKE | Hi Jolly | channels=%d", res->raw_data_channels);
            mn->clean(data);
            greet(afe);
        }

        if (listening && pending_show && uxSemaphoreGetCount(motion_available)) handle_command(afe, CMD_SHOW);

        bool busy = motors_enabled && uxSemaphoreGetCount(motion_available) == 0;
        const bool relaxing = atomic_load(&relax_active);
TickType_t half_period = pdMS_TO_TICKS((busy || relaxing) ? 120 : 500);
bool on = (!listening && !relaxing) || ((xTaskGetTickCount() / half_period) & 1);

        if (on != last_light || wake) {
            light(on);
            last_light = on;
        }

        if (wake || (cooldown && uxSemaphoreGetCount(motion_available))) continue;

        esp_mn_state_t state = mn->detect(data, res->data);

        if (state == ESP_MN_STATE_DETECTING) continue;

        if (state == ESP_MN_STATE_TIMEOUT && listening) ESP_LOGI("Jolly", "ASR window renewed");

        if (state == ESP_MN_STATE_DETECTED) {
            esp_mn_results_t *result = mn->get_results(data);

            if (result && result->num > 0) {
                const int id = result->command_id[0];
                const float prob = result->prob[0];

                if (id < 0 || id >= CMD_COUNT) {
                    mn->clean(data);
                    continue;
                }

                const bool priority = id == CMD_STOP || id == CMD_FREEZE;

                const float threshold = priority ? PRIORITY_THRESHOLD : id == CMD_NAME ? NAME_THRESHOLD : ACTION_THRESHOLD;
                ESP_LOGI("Jolly", "VOICE id=%d phrase=%d prob=%.3f threshold=%.3f", id, result->phrase_id[0], prob, threshold);

                if (!(prob >= threshold)) {
                    ESP_LOGI("Jolly", "REJECTED id=%d prob=%.3f", id, prob);
                    mn->clean(data);
                    continue;
                }

                if (priority) {
            if (listening || busy || (id == CMD_STOP && atomic_load(&relax_active))) handle_command(afe, id);

                } else if (listening) {
                    handle_command(afe, id);

                } else if (id == CMD_NAME_SHOW) {
                    ESP_LOGI("Jolly", "NAME + SHOW | prob=%.3f", prob);
                    set_listening(afe, true);
                    handle_command(afe, CMD_SHOW);

                } else if (id == CMD_NAME) {
                    ESP_LOGI("Jolly", "NAME | Джолик | prob=%.3f", prob);
                    greet(afe);
                }
            }
        }

        mn->clean(data);
    }

    mn->destroy(data);
    vTaskDelete(NULL);
}

static void servo_Task(void *arg)
{
    int id;

    while (1) {
        if (xQueueReceive(servo_cmd_queue, &id, portMAX_DELAY) != pdTRUE) continue;

        if (id < 0 || id >= CMD_COUNT || !commands[id].move) {
            xSemaphoreGive(motion_available);
            continue;
        }

        ESP_LOGI("Jolly", "START id=%d %s", id, commands[id].name);
        bool executed = servo_motion_checkpoint();

        if (executed)
            commands[id].move();
        servo_motion_wait(40);

        const bool stopped = servo_motion_stopped();

        if (stopped)
            servo_motion_recover();

        if (!servo_neutral_pwm()) {
            ESP_LOGW("Jolly", "Retry neutral PWM before next motion");
            servo_all_neutral();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }

        if (!servo_neutral_pwm()) {
            ESP_LOGE("Jolly", "Neutral PWM fault, movement locked");
            continue;
        }

        if (executed && !stopped && id != CMD_SHOW && id != CMD_WAKE) last_motion = id;
        ESP_LOGI("Jolly", "%s id=%d %s neutral=OK", stopped ? "STOPPED" : "DONE", id, commands[id].name);
        xSemaphoreGive(motion_available);
    }
}

static const struct {
    const char *name;
    int id;
} serial_commands[] = {
    {"good",     CMD_GOOD_BOY},
    {"sit",      CMD_SIT_DOWN},
    {"lie",      CMD_LIE_DOWN},
    {"stretch",  CMD_STRETCH},
    {"walk",     CMD_WALK},
    {"dance",    CMD_DANCE},
    {"wave",     CMD_WAVE},
    {"scratch",  CMD_SCRATCH},
    {"swim",     CMD_SWIM},
    {"bow",      CMD_BOW},
    {"show",     CMD_SHOW},
    {"disco",    CMD_DISCO},
    {"love",     CMD_LOVE},
    {"cute",     CMD_CUTE},
    {"angry",    CMD_ANGRY},
    {"back",     CMD_BACK},
    {"pushups",  CMD_PUSHUPS},
    {"shake",    CMD_SHAKE},
    {"sneak",    CMD_SNEAK},
    {"repeat",   CMD_REPEAT},
    {"surprise", CMD_SURPRISE},
    {"relax",    CMD_RELAX},
    {"dig", CMD_DIG},
    {"rock", CMD_ROCK},
    {"turn", CMD_TURN},
    {"ripple", CMD_RIPPLE},
    {"side", CMD_LIE_SIDE},
    {"dead", CMD_PLAY_DEAD},
};

static void serial_execute(const char *cmd)
{
    if (strcmp(cmd, "help") == 0) {
        printf("\nAvailable commands:\n");

        for (size_t i = 0; i < sizeof(serial_commands) / sizeof(serial_commands[0]); ++i) {
            printf("  %s\n", serial_commands[i].name);
        }

        printf("  stop\n");
        printf("  freeze\n");
        printf("  help\n");
        return;
    }

    if (strcmp(cmd, "stop") == 0) {
        motion_request(CMD_STOP);
        printf("STOP requested\n");
        return;
    }

    if (strcmp(cmd, "freeze") == 0) {
        motion_request(CMD_FREEZE);
        printf("FREEZE requested\n");
        return;
    }

    for (size_t i = 0; i < sizeof(serial_commands) / sizeof(serial_commands[0]); ++i) {

        if (strcmp(cmd, serial_commands[i].name) != 0) continue;

        int id = serial_commands[i].id;

        if (!motors_enabled) {
            printf("ERROR: motors disabled\n");
            return;
        }

        if (id == CMD_RELAX) {
            xSemaphoreTake(motion_control, portMAX_DELAY);
            atomic_store(&relax_active, true);
            xSemaphoreGive(motion_control);
            printf("RELAX enabled\n");
            return;
        }   

        if (!motion_take()) {
            printf("BUSY: wait for current animation\n");
            return;
        }

        if (id == CMD_REPEAT) {
            id = atomic_load(&last_motion);

            if (id < 0 || id >= CMD_COUNT || !commands[id].move) {
                xSemaphoreGive(motion_available);
                printf("ERROR: no previous motion\n");
                return;
            }
            printf("REPEAT: %s\n", commands[id].name);
        }

        if (id == CMD_SURPRISE) {
            id = select_surprise();
            printf("SURPRISE: %s\n", commands[id].name);
        }

        if (xQueueSend(servo_cmd_queue, &id, 0) != pdTRUE) {
            xSemaphoreGive(motion_available);
            printf("ERROR: queue full\n");
            return;
        }
        printf("OK: %s\n", cmd);
        return;
    }
    printf("Unknown command. Type help\n");
}

static void serial_Task(void *arg)
{
    char line[128];
    int pos = 0;
    uint8_t ch;
    bool overflow = false;

    printf("\nJOLLY USB CONTROL READY\n");
    printf("Type help for commands\n");

    while (1) {
        int n = usb_serial_jtag_read_bytes( &ch, 1, pdMS_TO_TICKS(100));
        if (n <= 0)
            continue;

        if (ch == '\r' || ch == '\n') {
            if (!overflow && pos > 0) {
                line[pos] = '\0';
                serial_execute(line);
            }
            pos = 0;
            overflow = false;
        }
        else if (ch == 8 || ch == 127) {
            if (pos > 0) pos--;
        }
        else if (ch >= 32 && ch <= 126) {
            if (pos < sizeof(line) - 1) line[pos++] = ch;
            else
                overflow = true;
        }
    }
}

void app_main()
{
    ESP_LOGI("Jolly", "Джолик | запуск");
    start_light();
    ESP_LOGI("Jolly", "Low poses | fold=%d | seat=%d", FLOOR_FOLD, SIT_REAR_DEG);
    check_show_plans();
    check_beats();
    servo_init();
    servo_cmd_queue = xQueueCreate(1, sizeof(int));
    motion_available = xSemaphoreCreateBinary();
    motion_control = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(servo_cmd_queue && motion_available && motion_control ? ESP_OK : ESP_ERR_NO_MEM);
    if (esp_reset_reason() == ESP_RST_BROWNOUT) {
        ESP_LOGE("Jolly", "Power dip detected, motors disabled until power cycle");
    } else {
        servo_all_neutral();
        motors_enabled = true;
        xSemaphoreGive(motion_available);
    }

    models = esp_srmodel_init("model");
    ESP_ERROR_CHECK(models && esp_srmodel_filter(models, ESP_WN_PREFIX, NULL) ? ESP_OK : ESP_ERR_NOT_FOUND);
    ESP_ERROR_CHECK(esp_board_init(16000, 2, 16));
    afe_config_t *afe_config = afe_config_init(esp_get_input_format(), models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
    ESP_ERROR_CHECK(afe_config ? ESP_OK : ESP_ERR_NO_MEM);
    afe_config->afe_linear_gain = 2.5f;
    afe_handle = esp_afe_handle_from_config(afe_config);
    ESP_ERROR_CHECK(afe_handle ? ESP_OK : ESP_ERR_NOT_FOUND);
    esp_afe_sr_data_t *afe_data = afe_handle->create_from_config(afe_config);
    afe_config_free(afe_config);
    ESP_ERROR_CHECK(afe_data ? ESP_OK : ESP_ERR_NO_MEM);
    task_flag = 1;
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(servo_Task, "servo", 4096, NULL, 5, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(detect_Task, "detect", 8192, afe_data, 5, NULL, 1) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(feed_Task, "feed", 8192, afe_data, 5, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(relax_Task,"relax",3072,NULL,3,NULL,0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    usb_serial_jtag_driver_config_t usb_config = {.tx_buffer_size = 1024, .rx_buffer_size = 1024};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_config));
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore( serial_Task, "serial", 4096, NULL, 3, NULL, 0 ) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
