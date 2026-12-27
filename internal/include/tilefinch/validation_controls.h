#ifndef TILEFINCH_VALIDATION_CONTROLS_H
#define TILEFINCH_VALIDATION_CONTROLS_H

/* Host and device lab controls. No switch storage or branch in shipping. */
#include <stdbool.h>
#if !defined(__PSP__) || defined(TILEFINCH_PSP_VALIDATION_LOG)
#define TILEFINCH_VALIDATION_CONTROLS 1
extern bool tilefinch_input_reference;
#else
#define tilefinch_input_reference false
#endif

#endif
