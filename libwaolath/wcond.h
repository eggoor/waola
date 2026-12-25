#pragma once

typedef struct wcond {
	pthread_cond_t cond;
	pthread_mutex_t m;
	BOOL isSet;
} wcond_t;
