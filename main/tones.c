/* Alert-tone tables + streaming renderer (pure C, host-tested; see
   tones.h). No ESP includes — the DAC pump in audio.c consumes this. */
#include "tones.h"

#include <math.h>
#include <string.h>

/* Peak deviation from the 8-bit DAC midpoint at 100% volume. Kept below
   full scale so the reference level stays gentle; volumes above 100%
   scale past the rails and the renderer clips (louder, square-ish). */
#define TONE_AMPLITUDE 100

/* ---- note tables ------------------------------------------------------ */

static const tone_note_t NOTES_CLASSIC[] = {
    {1000, 200}, {0, 100}, {1000, 200}, {0, 100}, {1000, 200},
};

/* Two quick strikes on E6, the second ringing out. */
static const tone_note_t NOTES_DING[] = {
    {1319, 130},
    {0, 90},
    {1319, 260},
};

/* Doorbell: E5 down to C5. */
static const tone_note_t NOTES_CHIME[] = {
    {659, 250},
    {523, 450},
};

/* Ascending C5-E5-G5 roll. */
static const tone_note_t NOTES_MARIMBA[] = {
    {523, 150},
    {659, 150},
    {784, 350},
};

/* Tarrega, Gran Vals opening phrase (public domain; the "Nokia tune"):
   E5 D#5 F#4 G#4 C#5 B4 D4 E4 B4 A4 C#4 E4 A4. */
static const tone_note_t NOTES_GRANVALS[] = {
    {659, 150}, {622, 150}, {370, 300}, {415, 300}, {554, 150}, {494, 150}, {294, 300},
    {330, 300}, {494, 150}, {440, 150}, {277, 300}, {330, 300}, {440, 600},
};

/* ---- wake-up melodies (13.2 s, 14.0 s, 12.9 s) ----------------------------
   Each loops under the alarm clock's ring. The tables are original or
   public-domain material, written out by hand. */

/* Rising broken chords C, Am, F, G (six notes each: root, third, fifth,
   octave, fifth, third; 400 ms a note, a 200 ms breath after each chord),
   then C and a long high C. Original. */
static const tone_note_t NOTES_WAKE_ARPEGGIO[] = {
    {523, 400}, {659, 400}, {784, 400}, {1047, 400},  {784, 400}, {659, 400}, {0, 200}, /* C  */
    {440, 400}, {523, 400}, {659, 400}, {880, 400},   {659, 400}, {523, 400}, {0, 200}, /* Am */
    {349, 400}, {440, 400}, {523, 400}, {698, 400},   {523, 400}, {440, 400}, {0, 200}, /* F  */
    {392, 400}, {494, 400}, {587, 400}, {784, 400},   {587, 400}, {494, 400}, {0, 200}, /* G  */
    {523, 400}, {659, 400}, {784, 400}, {1047, 1600},                                   /* C, held */
};

/* A bugle call in the manner of the traditional Reveille (public domain),
   simplified to the bugle's own notes G4 C5 E5 G5: a rising call, a
   falling answer, the triplet gallop, then a long G5. */
static const tone_note_t NOTES_WAKE_REVEILLE[] = {
    {392, 250}, {523, 250}, {659, 250}, {784, 750}, {0, 250},   {659, 250}, {523, 250}, {392, 750},
    {0, 250},   {523, 170}, {523, 170}, {523, 170}, {659, 500}, {523, 170}, {523, 170}, {523, 170},
    {784, 800}, {0, 300},   {392, 250}, {523, 250}, {659, 250}, {784, 750}, {0, 250},   {659, 250},
    {523, 250}, {392, 750}, {0, 250},   {523, 170}, {523, 170}, {523, 170}, {659, 500}, {523, 170},
    {523, 170}, {523, 170}, {784, 800}, {0, 300},   {392, 250}, {523, 250}, {659, 250}, {784, 1500},
};

/* Grieg, "Morning Mood" (Peer Gynt, Suite No. 1, 1875; public domain): the
   opening flute theme, simplified. The six-note figure sol-mi-re-do-re-mi
   (E major: B G# F# E F# G#) is stated twice, then again a step up in F#
   major (C# A# G# F# G# A#), then an octave above the first in E major
   (B G# F# E F# G#), and the call ends on a long E5. */
static const tone_note_t NOTES_WAKE_CLASSIC[] = {
    {494, 250}, {415, 250}, {370, 250}, {330, 250}, {370, 250}, {415, 500}, {494, 250}, {415, 250},
    {370, 250}, {330, 250}, {370, 250}, {415, 500}, {0, 300},   {554, 250}, {466, 250}, {415, 250},
    {370, 250}, {415, 250}, {466, 500}, {554, 250}, {466, 250}, {415, 250}, {370, 250}, {415, 250},
    {466, 500}, {0, 300},   {988, 250}, {831, 250}, {740, 250}, {659, 250}, {740, 250}, {831, 500},
    {988, 250}, {831, 250}, {740, 250}, {659, 250}, {740, 250}, {831, 500}, {0, 300},   {659, 1500},
};

#define N(tbl) (sizeof(tbl) / sizeof((tbl)[0]))

const char *const tones_names[TONE_COUNT] = {
    [TONE_CLASSIC] = "Classic beep",        [TONE_DING] = "Ding-ding",
    [TONE_CHIME] = "Gentle chime",          [TONE_MARIMBA] = "Marimba arpeggio",
    [TONE_GRANVALS] = "Gran Vals",          [TONE_CUSTOM] = "Custom WAV",
    [TONE_WAKE_ARPEGGIO] = "Wake arpeggio", [TONE_WAKE_REVEILLE] = "Wake reveille",
    [TONE_WAKE_CLASSIC] = "Wake classic",
};

static const tone_def_t TONES[TONE_COUNT] = {
    [TONE_CLASSIC] = {NOTES_CLASSIC, N(NOTES_CLASSIC), 4, 4},
    [TONE_DING] = {NOTES_DING, N(NOTES_DING), 4, 200},
    [TONE_CHIME] = {NOTES_CHIME, N(NOTES_CHIME), 8, 350},
    [TONE_MARIMBA] = {NOTES_MARIMBA, N(NOTES_MARIMBA), 4, 120},
    [TONE_GRANVALS] = {NOTES_GRANVALS, N(NOTES_GRANVALS), 6, 80},
    [TONE_CUSTOM] = {NULL, 0, 0, 0},
    [TONE_WAKE_ARPEGGIO] = {NOTES_WAKE_ARPEGGIO, N(NOTES_WAKE_ARPEGGIO), 6, 300},
    [TONE_WAKE_REVEILLE] = {NOTES_WAKE_REVEILLE, N(NOTES_WAKE_REVEILLE), 6, 80},
    [TONE_WAKE_CLASSIC] = {NOTES_WAKE_CLASSIC, N(NOTES_WAKE_CLASSIC), 20, 200},
};

const tone_def_t *tones_get(int id) {
    if (id < 0 || id >= TONE_COUNT)
        return NULL;
    return &TONES[id];
}

const char *tones_option_name(int idx) {
    if (idx < 0 || idx >= TONE_COUNT)
        return NULL;
    return tones_names[idx];
}

int tones_option_count(void) {
    return TONE_COUNT;
}

int tones_clamp_id(int idx, int fallback) {
    return (idx >= 0 && idx < TONE_COUNT) ? idx : fallback;
}

/* ---- chore reward jingles ----------------------------------------------
   Synthesised from the melodies' note sequences only (no samples). The sine
   renderer and the small speaker are the limit: recognisable, not identical. */

/* "Secret discovered": G5 F#5 D#5 A4 G#4 E5 G#5 C6, last note rings (~1 s). */
static const tone_note_t NOTES_REWARD_ZELDA[] = {
    {784, 100}, {740, 100}, {622, 100}, {440, 100}, {415, 100}, {659, 100}, {831, 100}, {1047, 300},
};

/* Coin: B5 short, then E6 rings (~0.6 s). */
static const tone_note_t NOTES_REWARD_COIN[] = {
    {988, 90},
    {1319, 510},
};

/* 1-up: E6 G6 E7 C7 D7 G7, quick even notes (~0.8 s). */
static const tone_note_t NOTES_REWARD_1UP[] = {
    {1319, 130}, {1568, 130}, {2637, 130}, {2093, 130}, {2349, 130}, {3136, 130},
};

const char *const reward_tones_names[REWARD_COUNT] = {
    [REWARD_OFF] = "Off",
    [REWARD_ZELDA] = "Zelda secret",
    [REWARD_COIN] = "Mario coin",
    [REWARD_1UP] = "Mario 1-up",
};

static const tone_def_t REWARD_TONES[REWARD_COUNT] = {
    [REWARD_OFF] = {NULL, 0, 0, 0},
    [REWARD_ZELDA] = {NOTES_REWARD_ZELDA, N(NOTES_REWARD_ZELDA), 4, 60},
    [REWARD_COIN] = {NOTES_REWARD_COIN, N(NOTES_REWARD_COIN), 2, 80},
    [REWARD_1UP] = {NOTES_REWARD_1UP, N(NOTES_REWARD_1UP), 4, 50},
};

const tone_def_t *reward_tones_get(int id) {
    if (id > REWARD_OFF && id < REWARD_COUNT)
        return &REWARD_TONES[id];
    return NULL;
}

const tone_def_t *reward_tones_resolve(uint16_t stored_sel, uint16_t volume) {
    if (volume == 0)
        return NULL;
    return reward_tones_get((int)stored_sel);
}

const char *reward_tones_option_name(int idx) {
    if (idx < 0 || idx >= REWARD_COUNT)
        return NULL;
    return reward_tones_names[idx];
}

int reward_tones_option_count(void) {
    return REWARD_COUNT;
}

/* ---- renderer ---------------------------------------------------------- */

/* One sine period = 256 LUT entries = (1 << 24) phase units. Built on
   first use — a 256-entry table is not worth carrying in the binary. */
static int8_t s_sine[256];
static int s_sine_ready;

static void sine_lut_init(void) {
    if (s_sine_ready)
        return;
    for (int i = 0; i < 256; i++) {
        s_sine[i] = (int8_t)lrintf(127.0f * sinf(6.283185307f * (float)i / 256.0f));
    }
    s_sine_ready = 1;
}

static void load_note(tone_player_t *p) {
    const tone_note_t *note = &p->def->notes[p->note_idx];
    p->sample_pos = 0;
    p->note_samples = (uint32_t)note->dur_ms * p->sample_rate / 1000u;
    p->phase = 0;
    p->phase_inc = (uint32_t)(((uint64_t)note->freq_hz << 24) / p->sample_rate);
}

void tones_player_init(tone_player_t *p, int id, uint32_t sample_rate) {
    tones_player_init_def(p, tones_get(id), sample_rate);
}

void tones_player_init_def(tone_player_t *p, const tone_def_t *def, uint32_t sample_rate) {
    sine_lut_init();
    memset(p, 0, sizeof(*p));
    p->sample_rate = sample_rate;
    p->def = (def && def->notes) ? def : NULL; /* TONE_CUSTOM/invalid: empty */
    p->peak = TONE_AMPLITUDE;                  /* 100% */
    if (p->def)
        load_note(p);
}

void tones_player_set_volume(tone_player_t *p, int volume_pct) {
    if (volume_pct < 0)
        volume_pct = 0;
    if (volume_pct > TONES_VOLUME_MAX)
        volume_pct = TONES_VOLUME_MAX;
    p->peak = (uint16_t)(TONE_AMPLITUDE * volume_pct / 100);
}

/* Linear attack, linear decay, both per note; min() of the two ramps and
   full scale, in Q15. A rest (freq 0) bypasses the envelope entirely. */
static uint32_t envelope_q15(const tone_player_t *p) {
    uint32_t env = 32768;
    uint32_t att = (uint32_t)p->def->attack_ms * p->sample_rate / 1000u;
    uint32_t dec = (uint32_t)p->def->decay_ms * p->sample_rate / 1000u;
    if (att > 0 && p->sample_pos < att) {
        uint32_t a = (p->sample_pos << 15) / att;
        if (a < env)
            env = a;
    }
    if (dec > 0) {
        uint32_t left = p->note_samples - p->sample_pos;
        if (left < dec) {
            uint32_t d = (left << 15) / dec;
            if (d < env)
                env = d;
        }
    }
    return env;
}

size_t tones_render(tone_player_t *p, uint8_t *out, size_t n) {
    if (!p->def)
        return 0;
    size_t written = 0;
    while (written < n) {
        if (p->sample_pos >= p->note_samples) {
            if (p->note_idx + 1 >= p->def->n_notes) {
                p->def = NULL; /* finished; stay finished */
                break;
            }
            p->note_idx++;
            load_note(p);
            continue; /* re-check: a note can be zero samples long */
        }
        const tone_note_t *note = &p->def->notes[p->note_idx];
        if (note->freq_hz == 0) {
            out[written] = 128;
        } else {
            int32_t s = s_sine[p->phase >> 16];
            int32_t scale = (int32_t)((envelope_q15(p) * p->peak) >> 15);
            int32_t v = (s * scale) / 127; /* peak > 127 drives into the rails */
            if (v > 127)
                v = 127;
            else if (v < -127)
                v = -127;
            out[written] = (uint8_t)(128 + v);
            p->phase = (p->phase + p->phase_inc) & 0xFFFFFFu;
        }
        p->sample_pos++;
        written++;
    }
    return written;
}
