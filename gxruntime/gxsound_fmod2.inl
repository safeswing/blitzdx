#include "std.h"
#include "gxsound.h"
#include "gxaudio.h"

#include <algorithm>

static float gxFmodClampVolume(float value)
{
    if (value < 0.0f) return 0.0f;
    if (value > 1.0f) return 1.0f;
    return value;
}

static float gxFmodClampPan(float value)
{
    if (value < -1.0f) return -1.0f;
    if (value > 1.0f) return 1.0f;
    return value;
}

gxSound::gxSound(gxAudio* a, gxAudioSample* s)
    : audio(a), defs_valid(true), def_freq(44100.0f), def_vol(1.0f), def_pan(0.0f), def_pri(128), sample(s)
{
    if (sample)
    {
        float frequency = def_freq;
        int priority = def_pri;
        if (FMOD_Sound_GetDefaults(sample, &frequency, &priority) == FMOD_OK)
        {
            def_freq = frequency;
            def_pri = priority;
        }
    }
}

gxSound::~gxSound()
{
    if (sample)
    {
        FMOD_Sound_Release(sample);
        sample = 0;
    }
}

void gxSound::setDefaults()
{
    if (!sample || defs_valid) return;

    if (FMOD_Sound_SetDefaults(sample, def_freq, def_pri) == FMOD_OK)
        defs_valid = true;
}

gxChannel* gxSound::play()
{
    setDefaults();
    gxChannel* channel = audio ? audio->play(sample) : 0;
    if (channel)
    {
        channel->setVolume(gxFmodClampVolume(def_vol));
        channel->setPan(gxFmodClampPan(def_pan));
        channel->setPaused(false);
    }
    return channel;
}

gxChannel* gxSound::play3d(const float pos[3], const float vel[3])
{
    setDefaults();
    gxChannel* channel = audio ? audio->play3d(sample, pos, vel) : 0;
    if (channel)
    {
        channel->setVolume(gxFmodClampVolume(def_vol));
        channel->setPaused(false);
    }
    return channel;
}

void gxSound::setLoop(bool loop)
{
    if (!sample) return;

    FMOD_MODE mode = FMOD_DEFAULT;
    if (FMOD_Sound_GetMode(sample, &mode) != FMOD_OK) return;

    mode &= ~(static_cast<FMOD_MODE>(FMOD_LOOP_OFF | FMOD_LOOP_NORMAL | FMOD_LOOP_BIDI));
    mode |= loop ? FMOD_LOOP_NORMAL : FMOD_LOOP_OFF;
    FMOD_Sound_SetMode(sample, mode);
}

void gxSound::setPitch(int hertz)
{
    def_freq = static_cast<float>(hertz);
    defs_valid = false;
}

void gxSound::setVolume(float volume)
{
    def_vol = gxFmodClampVolume(volume);
}

void gxSound::setPan(float pan)
{
    def_pan = gxFmodClampPan(pan);
}
