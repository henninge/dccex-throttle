/*
 * Copyright (c) 2020 Libre Solar Technologies GmbH
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/logging/log.h>

#include "thread_prios.h"
#include "queue.h"

LOG_MODULE_REGISTER(POTI);

#if !DT_NODE_EXISTS(DT_PATH(zephyr_user))
#error "No suitable devicetree overlay specified"
#endif

#define POTI_THREAD_STACK_SIZE 1024

static const struct adc_dt_spec adc_poti = ADC_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), 0);

static uint16_t samples[CONFIG_POTI_SAMPLES];
static const struct adc_sequence_options options = {
	.extra_samplings = CONFIG_POTI_SAMPLES - 1,
	.interval_us = 0,
};
static struct adc_sequence sequence = {
	.buffer = samples,
	.buffer_size = sizeof(samples),
	.options = &options,
};

/* Raw values beyond these limits count as full speed / speed 0. The poti is
 * connected backwards, so a low raw value means high speed. */
#define POTI_FULL_SPEED_RAW (CONFIG_POTI_MIN + CONFIG_POTI_DEADZONE)
#define POTI_ZERO_SPEED_RAW (CONFIG_POTI_MAX - CONFIG_POTI_DEADZONE)

BUILD_ASSERT(POTI_ZERO_SPEED_RAW > POTI_FULL_SPEED_RAW,
	"POTI_DEADZONE is too large for the range POTI_MIN..POTI_MAX");

static uint16_t calc_avg(uint16_t *samples);
static int32_t convert_to_speed(int32_t raw_val);
static bool has_speed_changed(int32_t speed, int32_t raw_val);
static int32_t poti_read(const struct adc_dt_spec *adc_poti);
static void poti_handle(int32_t value);
static void poti_poll_loop();
static bool poti_setup();
static void poti_thread_entry(void *arg1, void *arg2, void *arg3);


K_THREAD_DEFINE(poti_thread, POTI_THREAD_STACK_SIZE,
				poti_thread_entry, NULL, NULL, NULL,
				POTI_THREAD_PRIORITY, 0, 0);


static void poti_thread_entry(void *arg1, void *arg2, void *arg3) {
	LOG_INF("poti_thread starting");
	if (!poti_setup()) {
		return;
	}
	poti_poll_loop();
}

static bool poti_setup() {
	int err;

	/* Configure channel prior to sampling. */
	if (!adc_is_ready_dt(&adc_poti)) {
		LOG_ERR("ADC controller device %s not ready", adc_poti.dev->name);
		return false;
	}

	err = adc_channel_setup_dt(&adc_poti);
	if (err < 0) {
		LOG_ERR("Could not setup adcchannel (%d)", err);
		return false;
	}
	return true;
}

static void poti_poll_loop() {
	int32_t value;
	
	while (1) {
		value = poti_read(&adc_poti);
		if (value < 0) {
			LOG_WRN("Could not read (%d)", value);
		} else {
			poti_handle(value);
		}
		/* Always sleep: this is a cooperative thread, so without a sleep a
		 * failing ADC would block every other thread. */
		k_sleep(K_MSEC(CONFIG_POTI_POLL_MSEC));
	}
}

static int32_t poti_read(const struct adc_dt_spec *adc_poti) {
	(void)adc_sequence_init_dt(adc_poti, &sequence);

	int err = adc_read_dt(adc_poti, &sequence);
	if (err < 0) {
		return (int32_t)err;
	}
	return calc_avg(samples);
}

static uint16_t calc_avg(uint16_t *samples) {
	uint32_t sum = 0;
	for (int i = 0; i < CONFIG_POTI_SAMPLES; i++) {
		sum += samples[i];
	}
	return (uint16_t)(sum / CONFIG_POTI_SAMPLES);
}

static int32_t last_sent_speed;
static int32_t last_sent_raw;

static void poti_handle(int32_t raw_val) {
	int32_t speed = convert_to_speed(raw_val);
	if (has_speed_changed(speed, raw_val)) {
		LOG_INF("raw=%d speed=%d", raw_val, speed);
		queue_send_speed(speed);
		last_sent_speed = speed;
		last_sent_raw = raw_val;
	}
}

/* Hysteresis on the raw value filters ADC jitter. Speed 0 and full speed are
 * always sent, so the ends of the lever are reached reliably. */
static bool has_speed_changed(int32_t speed, int32_t raw_val) {
	if (speed == last_sent_speed) {
		return false;
	}
	if (speed == 0 || speed == SPEED_MAX) {
		return true;
	}
	return abs(raw_val - last_sent_raw) >= CONFIG_POTI_HYSTERESIS;
}

static int32_t convert_to_speed(int32_t raw_val) {
	if (raw_val >= POTI_ZERO_SPEED_RAW) {
		return 0;
	}
	if (raw_val <= POTI_FULL_SPEED_RAW) {
		return SPEED_MAX;
	}
	/* Linear in between, integer maths, inverted because of the wiring. */
	return SPEED_MAX * (POTI_ZERO_SPEED_RAW - raw_val)
		/ (POTI_ZERO_SPEED_RAW - POTI_FULL_SPEED_RAW);
}
