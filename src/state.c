#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "thread_prios.h"
#include "queue.h"
#include "state.h"

LOG_MODULE_REGISTER(STATE);

#define STATE_THREAD_STACK_SIZE 1024

/*
 * Two states:
 *   driving: the lever speed and the selected direction are sent as they change.
 *   stopped: an emergency stop is latched. Lever moves are remembered but not
 *            sent. Pressing a direction button releases the stop, and the loco
 *            takes the current lever speed in that direction.
 * The throttle boots into stopped, so the loco never starts on its own at
 * power-on, even if the lever is up.
 */
enum state {
	driving,
	stopped,
};

static const char *state_strings[] = {
	"Driving",
	"Stopped",
};

K_MSGQ_DEFINE(state_changed, sizeof(Velocity), 20, 1);

static void desired_state_thread_entry(void *arg1, void *arg2, void *arg3);
static bool handle_message(enum state *state, Velocity *velocity, struct message msg);
static void send_velocity(Velocity *velocity);

K_THREAD_DEFINE(desired_state_thread, STATE_THREAD_STACK_SIZE,
				desired_state_thread_entry, NULL, NULL, NULL,
				STATE_THREAD_PRIORITY, 0, 0);

static void log_message(struct message msg){
	char message_string[20];
	if(sprintf_message(message_string, msg) > 0){
		LOG_INF("Received message: %s", message_string);
	}
}

static void desired_state_thread_entry(void *arg1, void *arg2, void *arg3) {
	enum state current_state = stopped;
	Velocity velocity = {
		.speed = 0,
		.direction = DIR_FORWARD,
		.stop = true,
	};
	send_velocity(&velocity);
	while(1) {
		struct message msg = queue_wait_receive();
		log_message(msg);
		if(handle_message(&current_state, &velocity, msg)){
			LOG_INF("State: %s, speed %d, direction %d",
				state_strings[current_state], velocity.speed, velocity.direction);
			send_velocity(&velocity);
		}
	}
}

static void send_velocity(Velocity *velocity) {
	while (k_msgq_put(&state_changed, velocity, K_NO_WAIT) != 0) {
		/* message queue is full: purge old data & try again */
		k_msgq_purge(&state_changed);
	}
}

bool wait_velocity_change(Velocity *velocity, k_timeout_t timeout) {
	int result = k_msgq_get(&state_changed, velocity, timeout);
	bool has_changed = result == 0;
	return has_changed;
}

/* Applies one input message. velocity always holds the current lever speed
 * and selected direction; velocity->stop mirrors the stopped state.
 * Returns true if the result has to be published to the DCC send thread. */
static bool handle_message(enum state *state, Velocity *velocity, struct message msg) {
	switch(msg.type) {
	case MSG_SPEED: {
		bool changed = velocity->speed != msg.value;
		velocity->speed = msg.value;
		/* While stopped, only remember the lever position. */
		return *state == driving && changed;
	}
	case MSG_DIRECTION: {
		bool changed = velocity->direction != msg.value;
		velocity->direction = msg.value;
		if (*state == stopped) {
			*state = driving;
			velocity->stop = false;
			return true;
		}
		return changed;
	}
	case MSG_STOP:
		/* Always publish, so pressing stop again re-sends the stop. */
		*state = stopped;
		velocity->stop = true;
		return true;
	default:
		/* Function messages are not handled here. */
		return false;
	}
}
