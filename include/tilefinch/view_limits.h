/* Tilefinch Community License 1.0 — see LICENSE, Part A. */
#ifndef TILEFINCH_VIEW_LIMITS_H
#define TILEFINCH_VIEW_LIMITS_H

/* Accepted dimensions and budgets, not an allocation guarantee. */
enum {
    TILEFINCH_DEFAULT_WIDTH = 800, TILEFINCH_DEFAULT_HEIGHT = 480,
    TILEFINCH_MAX_WIDTH = 1920, TILEFINCH_MAX_HEIGHT = 1080,
    TILEFINCH_MIN_MIB = 16, TILEFINCH_DEFAULT_MIB = 32, TILEFINCH_MAX_MIB = 512,
    TILEFINCH_DESKTOP_DEFAULT_MIB = 384,
    /* Maximum virtual time advanced by one step, also the idle wake ceiling. */
    TILEFINCH_MAX_STEP_MS = 100
};
#endif
