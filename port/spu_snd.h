/* spu_snd.h: see spu_snd.c. The numbers are scripts/spu_snd_hook.py's list, in order. */
#pragma once
#define SND_COUNT 26
int spu_snd(spu_context* ctx, int k, void (*lifted)(spu_context*));
