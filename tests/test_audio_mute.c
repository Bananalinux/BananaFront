// PC test of audio.c's mute path (fast-forward): while muted the device is fed silence at the rate it drains
// (BlueALSA drops the A2DP transport when the writer stops), and unmuting writes the core's sound once - no burst
// from a backlog and no silence mixed into it. The fake ALSA device is drained by hand: tests/fake_alsa.
//   make test
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <alsa/asoundlib.h>  // the fake's test controls

#include "../src/audio.h"
#include "../src/bf.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    setenv("BANANAFRONT_AUDIO_SYNC_OPEN", "1", 1);  // no opening thread: the test drives the ring
    CHECK(bf_audio_open("fake", 40));                // 1920 frames (40 ms), period 480
    CHECK(fake_alsa_buffer() == 1920);
    bf_audio_set_rate(48000, 60, 60, true);
    fake_alsa_reset_stats();

    // fast-forward starts: the first flush primes the DRC's half-buffer fill with silence
    bf_audio_mute(true);
    bf_audio_flush();
    CHECK(fake_alsa_written_frames() == 960);
    CHECK(fake_alsa_queued() == 960);
    CHECK(fake_alsa_audible_frames() == 0);

    // 10 s at 60 Hz: each refresh's sound is dropped and exactly what the device took (800 frames) is written back
    int16_t sound[800 * 2];
    for (size_t i = 0; i < sizeof sound / sizeof sound[0]; i++) sound[i] = (int16_t)0x1234;
    uint64_t prev = fake_alsa_written_frames();
    bool paced = true;
    for (int i = 0; i < 600; i++) {
        bf_audio_batch(sound, 800);  // the core keeps producing sound while fast-forwarding
        fake_alsa_advance(800);
        bf_audio_flush();
        if (fake_alsa_written_frames() - prev != 800 || fake_alsa_queued() != 960) paced = false;
        prev = fake_alsa_written_frames();
    }
    CHECK(paced);                            // exactly what the device took, every refresh, for 10 s
    CHECK(fake_alsa_audible_frames() == 0);  // silence only, never the dropped core sound
    CHECK(fake_alsa_max_write() <= 960);     // primed once, then paced (no burst at any refresh)

    // a device underrun while muted is recovered and fed, still exactly one half buffer
    bf_audio_stats st;
    bf_audio_get_stats(&st, true);
    fake_alsa_xrun();
    prev = fake_alsa_written_frames();
    bf_audio_flush();
    bf_audio_get_stats(&st, false);
    CHECK(st.underruns == 1);
    CHECK(fake_alsa_written_frames() - prev == 960);
    CHECK(fake_alsa_queued() == 960);

    // unmute: the core's sound goes out in full, the first time only, and nothing stale is replayed after it
    bf_audio_mute(false);
    bf_audio_batch(sound, 800);  // the first frame after fast-forward
    fake_alsa_advance(800);      // the device drained the queued silence
    const uint64_t written0 = fake_alsa_written_frames(), audible0 = fake_alsa_audible_frames();
    bf_audio_flush();
    const uint64_t added = fake_alsa_written_frames() - written0;
    CHECK(added > 700 && added < 850);                             // ~800 resampled frames, not a backlog
    CHECK(fake_alsa_audible_frames() - audible0 == added);         // all of it the core's sound
    uint64_t now = fake_alsa_written_frames();
    bf_audio_flush();                                              // no new sound: no double feed
    CHECK(fake_alsa_written_frames() == now);
    fake_alsa_advance(800);
    bf_audio_flush();
    CHECK(fake_alsa_written_frames() == now);

    // a core that stops sending sound at normal speed: the device left alone, no underrun counted a refresh
    bf_audio_get_stats(&st, true);
    fake_alsa_xrun();
    bf_audio_flush();
    bf_audio_get_stats(&st, false);
    CHECK(st.underruns == 0);
    CHECK(fake_alsa_written_frames() == now);

    bf_audio_close();
    if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
    printf("all audio mute tests passed\n");
    return 0;
}
