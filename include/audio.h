#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Optional — every audio call self-initializes on first use per wake. */
void audio_init(void);

/* Play a tone_id_t (see tones.h) for the given number of cycles with a
   short gap between cycles; stop-flag aware. TONE_CUSTOM streams the
   assets-partition WAV and falls back to the chime when absent/invalid. */
void audio_play_tone(int tone_id, int cycles);

/* One play of a tone_id_t whose volume is read from `*volume_pct` again before
   every rendered chunk (1024 samples: 64 ms of synth, up to 128 ms of an 8 kHz
   WAV, plus up to ~256 ms of DMA lag before it is heard), so a ramp keeps
   climbing through a play. Percent, 0-TONES_VOLUME_MAX. The pointer is used only
   for this call and must outlive the playing task, not just the call site: give
   it static storage. Not the Alert volume: the caller owns the level (the alarm
   ring, alarm_ramp.h). */
void audio_play_tone_live(int tone_id, const volatile int *volume_pct);

/* Alert wrappers: tone comes from the HA-configurable NVS selection. */
void audio_beep_sequence(void);    /* timer expiry alarm */
void audio_break_alarm(void);      /* screen-break alarm */
void audio_bedtime_alarm(void);    /* bed-time alarm */
void audio_break_over_chime(void); /* short fixed chirp, fire-and-forget */
void audio_locate_alarm(void);     /* find-my-timer: classic beeps, max volume */
/* One reward jingle once the last chore is ticked: the HA "Chores done tone"
   selection (its own list, default Off), at the shared alert volume. Off or
   volume 0 returns without touching the DAC or amp. Not gated on quiet
   hours, like the alarms (only the pixels honour them); do not add a check. */
void audio_chores_done_chime(void);
void audio_stop(void);

#ifdef __cplusplus
}
#endif
