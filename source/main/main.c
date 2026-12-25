/*
   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/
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

enum {
    CMD_GOOD_BOY, CMD_SIT_DOWN, CMD_LIE_DOWN, CMD_STRETCH, CMD_WALK, CMD_DANCE,
    CMD_BYE, CMD_WAVE, CMD_SCRATCH, CMD_SWIM, CMD_BOW, CMD_NAME,
    CMD_SHOW, CMD_NAME_SHOW, CMD_STOP, CMD_DISCO, CMD_LOVE, CMD_CUTE, CMD_WAKE, 
    CMD_ANGRY, CMD_BACK, CMD_PUSHUPS, CMD_SHAKE, CMD_SNEAK,//новые

    CMD_COUNT,
};

typedef struct {
    const char *name;
    void (*move)(void);
} command_t;

static void run_show(void);
static void run_disco(void);
static atomic_bool cancel_sequence;
static bool pending_show;
static bool greeting_motion;

static const command_t commands[CMD_COUNT] = {
    [CMD_GOOD_BOY] = {"Good boy / Молодец", anim_good_boy}, 
    [CMD_SIT_DOWN] = {"Sit down / Сидеть", anim_sit_down}, 
    [CMD_LIE_DOWN] = {"Lie down / Лежать", anim_lie_down}, 
    [CMD_STRETCH] = {"Stretch / Потянись", anim_stretch}, 
    [CMD_WALK] = {"Come here / Ко мне", anim_walk}, 
    [CMD_DANCE] = {"Dance / Танцуй", anim_dance}, 
    [CMD_BYE] = {"Bye Jolly / Пока", NULL}, 
    [CMD_WAVE] = {"Wave / Лапу", anim_wave}, 
    [CMD_SCRATCH] = {"Scratch / Почешись", anim_scratch}, 
    [CMD_SWIM] = {"Swim / Плыви", anim_swim}, 
    [CMD_BOW] = {"Bow / Поклон", anim_bow},  
    [CMD_SHOW] = {"Show time / Покажи, что умеешь", run_show}, 
    [CMD_NAME_SHOW] = {"Джолик, покажи, что умеешь", NULL}, 
    [CMD_STOP] = {"Stop / Стоп", NULL}, 
    [CMD_DISCO] = {"Disco / Дискотека", run_disco}, 
    [CMD_CUTE] = {"Cute Jolly / Милый Джоулик", anim_cute},
    [CMD_LOVE] = {"I love you / Люблю тебя", anim_love}, 
    [CMD_WAKE] = {"Wake / Пробуждение", anim_wake}, 
    //новые
    [CMD_ANGRY] = {"Angry / Злись", anim_angry},
    [CMD_BACK] = {"Go back / Назад", anim_back},
    [CMD_PUSHUPS] = {"Push-ups / Отжимайся", anim_pushups}, 
    [CMD_SHAKE] = {"Shake / Отряхнись", anim_shake},
    [CMD_SNEAK] = {"Sneak / Подкрадись", anim_sneak},
};

static const struct { int id; const char *sounds; } vocabulary[] = {
    {CMD_GOOD_BOY, CONFIG_EN_SPEECH_COMMAND_ID0}, {CMD_GOOD_BOY, "McLcDfTS"}, {CMD_GOOD_BOY, "MnLnDfTS"}, {CMD_GOOD_BOY, "McLnDfTS"}, // Good boy / Молодец
    {CMD_SIT_DOWN, CONFIG_EN_SPEECH_COMMAND_ID1}, {CMD_SIT_DOWN, "SgDfT"}, {CMD_SIT_DOWN, "SmDfT"}, {CMD_SIT_DOWN, "SgDeT"}, // Sit down / Сидеть
    {CMD_LIE_DOWN, CONFIG_EN_SPEECH_COMMAND_ID2}, {CMD_LIE_DOWN, "LgrnT"}, {CMD_LIE_DOWN, "LmrnT"}, {CMD_LIE_DOWN, "LgrbT"}, // Lie down / Лежать
    {CMD_STRETCH, CONFIG_EN_SPEECH_COMMAND_ID3}, {CMD_STRETCH, "PcTgNmS"}, {CMD_STRETCH, "PcTYcNmS"}, // Stretch / Потянись
    {CMD_WALK, CONFIG_EN_SPEECH_COMMAND_ID4}, {CMD_WALK, "Kc MNf"}, {CMD_WALK, "Kb MNf"}, {CMD_WALK, "Kc MNe"}, // Come here / Ко мне
    {CMD_DANCE, CONFIG_EN_SPEECH_COMMAND_ID5}, {CMD_DANCE, "TnNTSoY"}, {CMD_DANCE, "TcNTSoY"}, {CMD_DANCE, "TnNTSo"}, // Dance / Танцуй
    {CMD_BYE, "Bi qnLm"}, {CMD_BYE, "Bi qbLm"}, {CMD_BYE, "PcKn"}, {CMD_BYE, "PKn"}, {CMD_BYE, "PcKa"}, {CMD_BYE, "PaKn"}, {CMD_BYE, "PcKn qnLgK"}, {CMD_BYE, "PcKn qbLgK"}, // Bye Jolly / Пока
    {CMD_WAVE, "WdV"}, {CMD_WAVE, "LnPo"}, {CMD_WAVE, "PcMnsm"}, {CMD_WAVE, "LbPo"}, // Wave / Лапу
    {CMD_SCRATCH, "SKRap"}, {CMD_SCRATCH, "PcpgsmS"}, {CMD_SCRATCH, "PcpmsmS"}, // Scratch / Почешись
    {CMD_SWIM, "SWgM"}, {CMD_SWIM, "PLgVm"}, {CMD_SWIM, "PLcVm"}, // Swim / Плыви
    {CMD_BOW, "Bt"}, {CMD_BOW, "PcKLbN"}, {CMD_BOW, "PcKLeN"}, {CMD_BOW, "PcKLnN"}, // Bow / Поклон
    {CMD_NAME, "hi qnLm"}, {CMD_NAME, "hi qbLm"}, {CMD_NAME, "hi qeLm"}, {CMD_NAME, "qnLgK"}, {CMD_NAME, "qbLgK"}, {CMD_NAME, "PRgVfT qnLgK"}, {CMD_NAME, "PRgVfT qbLgK"}, {CMD_NAME, "PRmVfT qnLgK"}, {CMD_NAME, "PRgVeT qbLgK"}, // Hi Jolly / Привет, Джолик
    {CMD_SHOW, "sb TiM"}, {CMD_SHOW, "sb Mm"}, {CMD_SHOW, "PcKnrg sTb oMfYs"}, {CMD_SHOW, "PcKcrg sTe oMfs"}, {CMD_SHOW, "PcKnrg sTn oMfcs"}, {CMD_SHOW, "PcKnrg sb"}, {CMD_SHOW, "PcKnrg sTb oMfs"}, {CMD_SHOW, "PcKcrg sTb oMfYs"}, // Show time / Покажи, что умеешь
    {CMD_NAME_SHOW, "qnLgK PcKnrg sTb oMfYs"}, {CMD_NAME_SHOW, "qbLgK PcKnrg sTn oMfcs"}, {CMD_NAME_SHOW, "qnLgK PcKcrg sTe oMfs"}, {CMD_NAME_SHOW, "qbLgK PcKnrg sTb oMfs"}, // Джолик, покажи, что умеешь
    {CMD_DISCO, "DgSKb"}, {CMD_DISCO, "DmSKb"}, {CMD_DISCO, "DgSKcTfKc"}, {CMD_DISCO, "DmSKnTfKn"}, {CMD_DISCO, "DgSKbTfKn"}, {CMD_DISCO, "DgSKcTeKn"}, // Disco / Дискотека
    {CMD_LOVE, "i LcV Yo"}, {CMD_LOVE, "LcV Yo"}, {CMD_LOVE, "LYoBLYo TgBYn"}, {CMD_LOVE, "LoBLo TmBn"}, {CMD_LOVE, "LoBLYo TmBYn"}, {CMD_LOVE, "LYoBLo TgBa"}, {CMD_LOVE, "LYoBLYo TmBYn"}, // I love you / Люблю тебя
    {CMD_CUTE, "KYoT qnLm"}, {CMD_CUTE, "KYoT qbLm"}, {CMD_CUTE, "MmLmY qbLgK"}, {CMD_CUTE, "MmLcY qbLgK"}, {CMD_CUTE, "MmLmY qnLgK"}, // Cute Jolly / Милый Джоулик
    {CMD_STOP, "STnP"}, {CMD_STOP, "STbP"}, {CMD_STOP, "STeP"}, {CMD_STOP, "STaP"}, // Stop / Стоп
    //новые 
    {CMD_ANGRY, "aNGRm"}, {CMD_ANGRY, "ZLgS"}, {CMD_ANGRY, "ZLmS"}, {CMD_ANGRY, "ZLgSmS"}, // Angry / Злись
    {CMD_BACK, "Gb BaK"}, {CMD_BACK, "NnZnD"}, {CMD_BACK, "NcZnT"}, // Go back / Назад
    {CMD_PUSHUPS, "PoS cPS"}, {CMD_PUSHUPS, "cTrgMnYSn"}, {CMD_PUSHUPS, "cTrmMnYSn"}, // Push-ups / Отжимайся
    {CMD_SHAKE, "sdK"}, {CMD_SHAKE, "cTRgXNmS"}, {CMD_SHAKE, "cTRmXNmS"}, // Shake / Отряхнись
    {CMD_SNEAK, "snK"}, {CMD_SNEAK, "pQtkraDis"}, // Sneak / Подкрадись
    
};

#define SHOW_LENGTH 4

static const int tricks[] = {
    CMD_BOW,
    CMD_CUTE,
    CMD_LOVE,
    CMD_SCRATCH,
    CMD_LIE_DOWN,
    CMD_SIT_DOWN,
    CMD_STRETCH,
    CMD_SWIM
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
            ESP_ERROR_CHECK(id >= 0 && id < CMD_COUNT && id != CMD_SHOW &&
                            id != CMD_WALK && commands[id].move ? ESP_OK : ESP_FAIL);
            for (int j = 0; j < i; ++j)
                ESP_ERROR_CHECK(plan[j] != id ? ESP_OK : ESP_FAIL);
        }
        first = plan[0];
        last = plan[SHOW_LENGTH - 1];
    }
    ESP_LOGI("Jolly", "SHOW | 128 plans OK | 4 distinct tricks | no walk");
}

static int last_motion = CMD_WAVE;

static void run_show(void)
{
    static int last_first = -1;
    int plan[SHOW_LENGTH];

    plan_show(plan, last_first, last_motion);

    for (int i = 0; i < SHOW_LENGTH; ++i) {
        if (atomic_load(&cancel_sequence)) break;

        int id = plan[i];

        if (i == 0) last_first = id;

        ESP_LOGI("Jolly", "SHOW step=%d/%d id=%d %s",
                 i + 1, SHOW_LENGTH, id, commands[id].name);

        commands[id].move();

        last_motion = id;

        vTaskDelay(pdMS_TO_TICKS(40));

        if (!servo_neutral_pwm()) {
            ESP_LOGW("Jolly", "SHOW ended: check neutral PWM");
            return;
        }

        if (i + 1 != SHOW_LENGTH) {
            for (int j = 0; j < 8 &&
                 !atomic_load(&cancel_sequence); j++) {
                vTaskDelay(pdMS_TO_TICKS(50));
            }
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

    // 20 ms at 16 kHz. Remove the DC component before comparing frame power.
    int64_t power = (b->squares - (int64_t)b->sum * b->sum / FRAME_SAMPLES) / FRAME_SAMPLES;
    b->samples = b->sum = 0;
    b->squares = 0;
    bool attack = !b->hold && power > 15 * 15 &&
              power * 2 > 3 * b->average &&
              power * 4 > 5 * b->previous;
    b->average += (power - b->average) / 16;
    b->previous = power;
    if (b->hold) --b->hold;
    if (attack) b->hold = 5;  // 360 ms between triggers, including servo return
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
    TickType_t start = xTaskGetTickCount();
    while (!atomic_load(&cancel_sequence) &&
           xTaskGetTickCount() - start < pdMS_TO_TICKS(DISCO_MS - 300)) {
        if (atomic_exchange(&beat_pending, false)) {
            anim_disco_step((steps & 1) != 0);
            ++steps;
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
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
    while (task_flag)
    {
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
            ESP_LOGI("Jolly", "Mic min=%d max=%d span=%d | %s", low, high, high-low,
                     high-low < 8 ? "check microphone" : "audio active");
            samples = 0;
            low = INT16_MAX;
            high = INT16_MIN;
        }

        afe_handle->feed(afe_data, i2s_buff);
    }
    if (i2s_buff)
    {
        free(i2s_buff);
        i2s_buff = NULL;
    }
    vTaskDelete(NULL);
}

static bool listening;
static bool motors_enabled;
static TickType_t last_bye;
static bool cooldown;

// XIAO Sense has a single microphone.
#define WAKE_THRESHOLD 0.55f
#define NAME_THRESHOLD 0.85f
#define ACTION_THRESHOLD 0.85f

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
    } else {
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
    if (!listening || id < 0 || id >= CMD_COUNT || id == CMD_NAME) {
        ESP_LOGI("Jolly", "SKIP id=%d inactive or invalid", id);
        return;
    }
    if (id == CMD_BYE || id == CMD_STOP) {
        pending_show = false;
        greeting_motion = false;
        atomic_store(&cancel_sequence, true);
        if (id == CMD_BYE) set_listening(afe, false);
        else ESP_LOGI("Jolly", "STOP | finish current trick, stay listening");
        return;
    }
    if (id == CMD_NAME_SHOW) id = CMD_SHOW;
    if (id == CMD_SHOW && greeting_motion && motors_enabled && !uxSemaphoreGetCount(motion_available)) {
        pending_show = true;
        ESP_LOGI("Jolly", "SHOW queued after greeting");
        return;
    }
    if (!commands[id].move || !motors_enabled || xSemaphoreTake(motion_available, 0) != pdTRUE) {
        ESP_LOGI("Jolly", "SKIP id=%d busy or motors off", id);
        return;
    }
    greeting_motion = false;
    if (id == CMD_SHOW || id == CMD_DISCO) {
        pending_show = false;
        atomic_store(&cancel_sequence, false);
    }
    if (xQueueSend(servo_cmd_queue, &id, 0) != pdTRUE) {
        xSemaphoreGive(motion_available);
        ESP_LOGW("Jolly", "Command queue full");
    }
}


static void greet(esp_afe_sr_data_t *afe)
{
    if (listening || cooldown) return;

    set_listening(afe, true);

    if (motors_enabled &&
        xSemaphoreTake(motion_available, 0) == pdTRUE) {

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
    ESP_ERROR_CHECK(mn->get_samp_chunksize(data) == afe_handle->get_fetch_chunksize(afe)
                    ? ESP_OK : ESP_ERR_INVALID_SIZE);
    ESP_ERROR_CHECK(esp_mn_commands_alloc(mn, data));
    int loaded = 0;
    for (size_t i = 0; i < sizeof(vocabulary) / sizeof(vocabulary[0]); ++i) {
        if (esp_mn_commands_add(vocabulary[i].id, vocabulary[i].sounds) == ESP_OK)
            ++loaded;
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
        for (int i = 0; i < res->data_size / sizeof(int16_t); i++) {
            int v = abs((int)res->data[i]);
            if (v > peak) peak = v;
        }
        if (res->vad_state == VAD_SPEECH) ++speech_frames;
        if (xTaskGetTickCount() - last_status >= pdMS_TO_TICKS(3500)) {
            ESP_LOGI("Jolly", "ASR %s peak=%d speech_frames=%d", listening ? "LISTEN" : "IDLE", peak, speech_frames);
            peak = 0;
            speech_frames = 0;
            last_status = xTaskGetTickCount();
        }
        if (cooldown && xTaskGetTickCount() - last_bye >= pdMS_TO_TICKS(1600))
            cooldown = false;
        bool wake = !listening && !cooldown &&
                    (res->wakeup_state == WAKENET_DETECTED ||
                     res->wakeup_state == WAKENET_CHANNEL_VERIFIED);
        if (wake) {
            ESP_LOGI("Jolly", "WAKE | Hi Jolly | channels=%d", res->raw_data_channels);
            mn->clean(data);
            greet(afe);
        }
        if (listening && pending_show && uxSemaphoreGetCount(motion_available)) {
            handle_command(afe, CMD_SHOW);
        }
        bool busy = motors_enabled && uxSemaphoreGetCount(motion_available) == 0;
        TickType_t half_period = pdMS_TO_TICKS(busy ? 120 : 500);
        bool on = !listening || ((xTaskGetTickCount() / half_period) & 1);
        if (on != last_light || wake) {
            light(on);
            last_light = on;
        }
        if (cooldown || wake) continue;
        esp_mn_state_t state = mn->detect(data, res->data);
        if (state == ESP_MN_STATE_DETECTING) continue;
        if (state == ESP_MN_STATE_TIMEOUT && listening) ESP_LOGI("Jolly", "ASR window renewed");
        if (state == ESP_MN_STATE_DETECTED) {
            esp_mn_results_t *result = mn->get_results(data);
            if (result && result->num > 0) {
                int id = result->command_id[0];
                float prob = result->prob[0];
                if (!listening) ESP_LOGI("Jolly", "IDLE candidate id=%d prob=%.3f", id, prob);
                if (listening) {
                    ESP_LOGI("Jolly", "VOICE id=%d phrase=%d prob=%.3f", id, result->phrase_id[0], prob);
                    handle_command(afe, id);
                } else if (!listening && id == CMD_NAME_SHOW && prob >= ACTION_THRESHOLD) {
                    ESP_LOGI("Jolly", "NAME + SHOW | prob=%.3f", prob);
                    set_listening(afe, true);
                    handle_command(afe, CMD_SHOW);
                } else if (!listening && id == CMD_NAME && prob >= NAME_THRESHOLD) {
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
        commands[id].move();
        if (id != CMD_SHOW) last_motion = id;
        vTaskDelay(pdMS_TO_TICKS(40));
        if (!servo_neutral_pwm()) {
            ESP_LOGW("Jolly", "Retry neutral PWM before next motion");
            servo_all_neutral();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        if (!servo_neutral_pwm()) {
            ESP_LOGE("Jolly", "Neutral PWM fault, movement locked");
            continue;
        }
        ESP_LOGI("Jolly", "DONE id=%d %s neutral=OK", id, commands[id].name);
        xSemaphoreGive(motion_available);
    }
}

static const struct {
    const char *name;
    int id;
} serial_commands[] = {
    {"good",    CMD_GOOD_BOY},
    {"sit",     CMD_SIT_DOWN},
    {"lie",     CMD_LIE_DOWN},
    {"stretch", CMD_STRETCH},
    {"walk",    CMD_WALK},
    {"dance",   CMD_DANCE},
    {"wave",    CMD_WAVE},
    {"scratch", CMD_SCRATCH},
    {"swim",    CMD_SWIM},
    {"bow",     CMD_BOW},
    {"show",    CMD_SHOW},
    {"disco",   CMD_DISCO},
    {"love",    CMD_LOVE},
    {"cute",    CMD_CUTE},
    //новые
    {"angry", CMD_ANGRY},
    {"back", CMD_BACK},
    {"pushups", CMD_PUSHUPS},
    {"shake", CMD_SHAKE},
    {"sneak", CMD_SNEAK},
};

static void serial_execute(const char *cmd)
{
    if (strcmp(cmd, "help") == 0) {
        printf("\nAvailable commands:\n");

        for (int i = 0; i < sizeof(serial_commands) /
                            sizeof(serial_commands[0]); i++) {
            printf("  %s\n", serial_commands[i].name);
        }

        printf("  stop\n");
        printf("  help\n");
        return;
    }

    if (strcmp(cmd, "stop") == 0) {
        atomic_store(&cancel_sequence, true);
        printf("STOP requested\n");
        return;
    }

    for (int i = 0; i < sizeof(serial_commands) /
                        sizeof(serial_commands[0]); i++) {

        if (strcmp(cmd, serial_commands[i].name) != 0)
            continue;

        int id = serial_commands[i].id;

        if (!motors_enabled) {
            printf("ERROR: motors disabled\n");
            return;
        }

        if (xSemaphoreTake(motion_available, 0) != pdTRUE) {
            printf("BUSY: wait for current animation\n");
            return;
        }

        atomic_store(&cancel_sequence, false);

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
        int n = usb_serial_jtag_read_bytes(
            &ch, 1, pdMS_TO_TICKS(100)
        );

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
            if (pos > 0)
                pos--;
        }
        else if (ch >= 32 && ch <= 126) {
            if (pos < sizeof(line) - 1)
                line[pos++] = ch;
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
    ESP_ERROR_CHECK(servo_cmd_queue && motion_available ? ESP_OK : ESP_ERR_NO_MEM);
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

        usb_serial_jtag_driver_config_t usb_config = {
        .tx_buffer_size = 1024,
        .rx_buffer_size = 1024
    };

    ESP_ERROR_CHECK(
        usb_serial_jtag_driver_install(&usb_config)
    );

    ESP_ERROR_CHECK(
        xTaskCreatePinnedToCore(
            serial_Task,
            "serial",
            4096,
            NULL,
            3,
            NULL,
            0
        ) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM
    );
}
