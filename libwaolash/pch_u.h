#pragma once

#include <sys/socket.h>
#include <netinet/in.h>

#include <errno.h>
#include <unistd.h>
#include <stdarg.h>

#include <net/if.h>
#include <net/ethernet.h>
#include <arpa/inet.h>

#if defined(__APPLE__) || defined(__MACH__) || defined(__FreeBSD__)
#include "pch_m.h"
#endif

typedef int BOOL;
#define FALSE 0
#define TRUE 1
