#pragma once

#include <SDL3/SDL.h>
#include <tilefinch/embed.h>

/* SDL and FFmpeg stay on the desktop side of the public player contract. */
typedef struct Decoder Decoder;
typedef struct {
    Decoder *decoder;
    uint64_t request, position_ms, duration_ms;
    unsigned frames, audio_blocks;
    bool paused, dirty;
    bool inline_audio;
    const void *pending;
    size_t pending_size;
} DesktopPlayer;

bool player_open(DesktopPlayer *p, const char *path);
bool player_command(void *context, const TilefinchEvent *event, uint64_t previous);
void player_stop(void *context, uint64_t request);
bool player_seek(DesktopPlayer *p, uint64_t ms);
bool player_pause(DesktopPlayer *p, bool pause);
TilefinchPlayerState player_tick(DesktopPlayer *p, SDL_Renderer *renderer);
bool player_paint(DesktopPlayer *p, SDL_Renderer *renderer, int width, int height);
