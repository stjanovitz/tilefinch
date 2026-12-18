#ifndef TILEFINCH_MEDIA_COMMANDS_H
#define TILEFINCH_MEDIA_COMMANDS_H

#include "tilefinch/action_types.h"

/* Shared value protocol between a page and a native player. No script
 * runtime, DOM or decoder ownership crosses this boundary. */
/* The navigation/fetch layers serialize URLs into 2 KiB buffers. Keeping the
   media bridge at the same bound avoids carrying an extra 2 KiB in every
   ScriptMediaRequest stack object for a URL no downstream player can use. */
#define SCRIPT_MEDIA_SOURCE_CAPACITY 2048
/* The element's title attribute, the player's name for audio when the
   stream names nothing better. Longer titles are cut. */
#define SCRIPT_MEDIA_TITLE_CAPACITY 96

typedef enum {
    SCRIPT_MEDIA_COMMAND_LOAD = 0,
    SCRIPT_MEDIA_COMMAND_PLAY,
    SCRIPT_MEDIA_COMMAND_PAUSE,
    SCRIPT_MEDIA_COMMAND_SEEK
} ScriptMediaCommand;

typedef struct {
    ScriptMediaCommand command;
    int64_t node_handle;
    double value;
    bool audio_only;
    TilefinchRequestMode mode;
    TilefinchCredentialsMode credentials;
    char source[SCRIPT_MEDIA_SOURCE_CAPACITY];
    char title[SCRIPT_MEDIA_TITLE_CAPACITY];
} ScriptMediaRequest;

typedef enum {
    SCRIPT_MEDIA_STATE_LOADING = 0,
    SCRIPT_MEDIA_STATE_PAUSED,
    SCRIPT_MEDIA_STATE_PLAYING,
    SCRIPT_MEDIA_STATE_ENDED,
    SCRIPT_MEDIA_STATE_ERROR
} ScriptMediaState;

#endif
