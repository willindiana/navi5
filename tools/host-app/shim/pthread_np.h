/* Navi5 host app — FreeBSD pthread extras main.cpp's crash handler names.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <pthread.h>
static inline int pthread_attr_get_np(pthread_t, pthread_attr_t *) { return -1; }
