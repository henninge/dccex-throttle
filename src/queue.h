#ifndef _QUEUE_H_
#define _QUEUE_H_

#include <stdint.h>
#include <stdbool.h>

#define MSG_SPEED 0
#define MSG_DIRECTION 1
#define MSG_STOP 2
#define MSG_FUNC_ON 3
#define MSG_FUNC_OFF 4

#define DIR_FORWARD ((int16_t)1)
#define DIR_BACKWARD ((int16_t)0)

/* Highest speed for the DCC-EX <t> command. DCC-EX accepts 0-126 and
 * answers 127 with <X> (rejected), even though its docs say 0-127. */
#define SPEED_MAX 126

struct message {
	int16_t type;
	int16_t value;
};

extern void queue_send_speed(int16_t speed);
extern void queue_send_direction(int16_t direction);
extern void queue_send_stop();
extern void queue_send_function_on(uint8_t fn);
extern void queue_send_function_on(uint8_t fn);
extern struct message queue_wait_receive();
extern void send_velocity_zero();
extern int sprintf_message(char *buf, struct message msg);

#endif