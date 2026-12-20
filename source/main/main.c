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

enum { CMD_GOOD_BOY, CMD_SIT_DOWN, CMD_LIE_DOWN, CMD_STRETCH, CMD_WALK, CMD_DANCE, CMD_BYE };
static const char *const phrases[] = {
    "Good boy", "Sit down", "Lie down", "Stretch", "Come here", "Dance", "Bye Jolly"
};
static const char *const phonemes[] = {
    CONFIG_EN_SPEECH_COMMAND_ID0, CONFIG_EN_SPEECH_COMMAND_ID1, CONFIG_EN_SPEECH_COMMAND_ID2,
    CONFIG_EN_SPEECH_COMMAND_ID3, CONFIG_EN_SPEECH_COMMAND_ID4, CONFIG_EN_SPEECH_COMMAND_ID5,
    "Bi qnLm"
};
static void (*const moves[])(void) = {
    anim_good_boy, anim_sit_down, anim_lie_down, anim_stretch, anim_walk, anim_dance
};
_Static_assert(sizeof(moves) / sizeof(moves[0]) == CMD_BYE, "Motion table mismatch");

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

    int samples = 0, low = INT16_MAX, high = INT16_MIN;
    while (task_flag)
    {
        if (esp_get_feed_data(true, i2s_buff, audio_chunksize * sizeof(int16_t) * feed_channel) != ESP_OK) {
            ESP_LOGE("Jolly", "Microphone read failed");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        for (int i = 0; i < audio_chunksize; ++i) {
            int v = i2s_buff[i];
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

static void set_listening(esp_afe_sr_data_t *afe, bool enabled)
{
    listening = enabled;
    if (enabled) {
        afe_handle->disable_wakenet(afe);
        ESP_LOGI("Jolly", "LISTEN | Hi Jolly | say Bye Jolly to finish");
    } else {
        afe_handle->enable_wakenet(afe);
        ESP_LOGI("Jolly", "IDLE | Bye Jolly | waiting for Hi Jolly");
    }
    if (!enabled) light(true);
}

static void handle_command(esp_afe_sr_data_t *afe, int id)
{
    if (!listening || id < 0 || id > CMD_BYE) {
        ESP_LOGI("Jolly", "SKIP id=%d inactive or invalid", id);
        return;
    }
    if (id == CMD_BYE) {
        set_listening(afe, false);
        return;
    }
    if (!motors_enabled || xSemaphoreTake(motion_available, 0) != pdTRUE) {
        ESP_LOGI("Jolly", "SKIP id=%d busy or motors off", id);
        return;
    }
    if (xQueueSend(servo_cmd_queue, &id, 0) != pdTRUE) {
        xSemaphoreGive(motion_available);
        ESP_LOGW("Jolly", "Command queue full");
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
    for (int id=0; id<=CMD_BYE; id++) {
        ESP_ERROR_CHECK(esp_mn_commands_add(id, phonemes[id]));
    }
    ESP_ERROR_CHECK(esp_mn_commands_add(CMD_BYE, "Bi qbLm"));
    ESP_ERROR_CHECK(esp_mn_commands_update() == NULL ? ESP_OK : ESP_FAIL);
    esp_mn_commands_print();
    mn->print_active_speech_commands(data);
    light(true);
    ESP_LOGI("Jolly", "USER_LED GPIO21 ON");
    ESP_LOGI("Jolly", "Sit profile 115 | staged rise | settle 1000 ms");
    ESP_LOGI("Jolly", "Ready | Hi Jolly -> commands -> Bye Jolly");
    bool last_light = true;
    while (task_flag) {
        afe_fetch_result_t *res = afe_handle->fetch(afe);
        if (!res || res->ret_value == ESP_FAIL || !res->data) {
            ESP_LOGW("Jolly", "Audio fetch failed");
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }
        bool wake = (res->raw_data_channels == 1 && res->wakeup_state == WAKENET_DETECTED) ||
                    (res->raw_data_channels > 1 && res->wakeup_state == WAKENET_CHANNEL_VERIFIED);
        if (!listening && wake) {
            mn->clean(data);
            set_listening(afe, true);
        }
        bool busy = motors_enabled && uxSemaphoreGetCount(motion_available) == 0;
        TickType_t half_period = pdMS_TO_TICKS(busy ? 120 : 500);
        bool on = !listening || ((xTaskGetTickCount() / half_period) & 1);
        if (on != last_light || wake) {
            light(on);
            last_light = on;
        }
        if (!listening || wake) continue;
        esp_mn_state_t state = mn->detect(data, res->data);
        if (state == ESP_MN_STATE_DETECTING) continue;
        if (state == ESP_MN_STATE_DETECTED) {
            esp_mn_results_t *result = mn->get_results(data);
            if (result && result->num > 0) {
                int id = result->command_id[0];
                ESP_LOGI("Jolly", "VOICE id=%d prob=%.3f", id, result->prob[0]);
                handle_command(afe, id);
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
        ESP_LOGI("Jolly", "START id=%d %s", id, phrases[id]);
        moves[id]();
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
        ESP_LOGI("Jolly", "DONE id=%d %s neutral=OK", id, phrases[id]);
        xSemaphoreGive(motion_available);
    }
}

void app_main()
{
    start_light();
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
    afe_handle = esp_afe_handle_from_config(afe_config);
    ESP_ERROR_CHECK(afe_handle ? ESP_OK : ESP_ERR_NOT_FOUND);
    esp_afe_sr_data_t *afe_data = afe_handle->create_from_config(afe_config);
    afe_config_free(afe_config);
    ESP_ERROR_CHECK(afe_data ? ESP_OK : ESP_ERR_NO_MEM);
    task_flag = 1;
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(servo_Task, "servo", 4096, NULL, 5, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(detect_Task, "detect", 8192, afe_data, 5, NULL, 1) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(feed_Task, "feed", 8192, afe_data, 5, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
