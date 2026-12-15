#ifndef TILEFINCH_SDK_TURN_H
#define TILEFINCH_SDK_TURN_H

/* Only the installed SDK has budgeted turns. Never set for ordinary steps
   or on a worker. Nested owner pumps spend the same stack-owned allowance. */
#ifdef TILEFINCH_LIBRARY
#include "tilefinch/scheduling.h"

typedef struct {
    TilefinchTurnOptions options;
    TilefinchTurnReport *report;
    uint64_t start, last;
    TilefinchTurnPhase phase;
} TfTurn;

extern _Thread_local TfTurn *tf_turn;
bool tf_turn_admit(TilefinchTurnPhase phase);
unsigned tf_turn_remaining(void);
#endif
#endif
