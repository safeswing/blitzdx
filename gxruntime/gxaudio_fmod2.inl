#include "std.h"
#include "gxaudio.h"
#include "gxruntime.h"

#include <algorithm>
#include <cctype>
#include <mmsystem.h>

// FMOD Core 2.04 import library. The project working directory for
// bbruntime_dll is its own directory, so ..\fmod375 resolves to the repo root.
#if defined(_DEBUG)
#pragma comment(lib, "..\\fmod375\\x64\\lib\\x64\\fmodL_vc.lib")
#else
#pragma comment(lib, "..\\fmod375\\x64\\lib\\x64\\fmod_vc.lib")
#endif

namespace
{
    struct StaticChannel : public gxChannel
    {
        virtual void play() = 0;
    };

    static std::set<gxSound*> sound_set;
    static std::vector<gxChannel*> channels;
    static std::map<std::string, StaticChannel*> songs;
    static std::vector<class SoundChannel*> soundChannels;
    static size_t next_chan = 0;

    static float clampVolume(float value)
    {
        if (value < 0.0f) return 0.0f;
        if (value > 1.0f) return 1.0f;
        return value;
    }

    static float clampPan(float value)
    {
        if (value < -1.0f) return -1.0f;
        if (value > 1.0f) return 1.0f;
        return value;
    }

    static FMOD_VECTOR makeVector(const float value[3])
    {
        FMOD_VECTOR result;
        result.x = value[0];
        result.y = value[1];
        result.z = value[2];
        return result;
    }

    class SoundChannel : public gxChannel
    {
    public:
        SoundChannel() : channel(0) {}
        ~SoundChannel() { stop(); }

        void set(FMOD_CHANNEL* value) { channel = value; }

        void stop()
        {
            if (channel)
            {
                FMOD_Channel_Stop(channel);
                channel = 0;
            }
        }

        void setPaused(bool paused)
        {
            if (channel) FMOD_Channel_SetPaused(channel, paused ? 1 : 0);
        }

        void setPitch(int pitch)
        {
            if (channel) FMOD_Channel_SetFrequency(channel, static_cast<float>(pitch));
        }

        void setVolume(float volume)
        {
            if (channel) FMOD_Channel_SetVolume(channel, clampVolume(volume));
        }

        void setPan(float pan)
        {
            if (channel) FMOD_Channel_SetPan(channel, clampPan(pan));
        }

        void set3d(const float pos[3], const float vel[3])
        {
            if (!channel) return;
            const FMOD_VECTOR position = makeVector(pos);
            const FMOD_VECTOR velocity = makeVector(vel);
            FMOD_Channel_Set3DAttributes(channel, &position, &velocity);
        }

        bool isPlaying()
        {
            if (!channel) return false;
            FMOD_BOOL playing = 0;
            return FMOD_Channel_IsPlaying(channel, &playing) == FMOD_OK && playing != 0;
        }

    private:
        FMOD_CHANNEL* channel;
    };

    static gxChannel* allocSoundChannel(FMOD_CHANNEL* channel)
    {
        for (size_t attempt = 0; attempt < soundChannels.size(); ++attempt)
        {
            const size_t index = next_chan;
            next_chan = (next_chan + 1) % soundChannels.size();

            SoundChannel* wrapper = soundChannels[index];
            if (!wrapper)
            {
                wrapper = new SoundChannel();
                soundChannels[index] = wrapper;
                channels.push_back(wrapper);
            }
            else if (wrapper->isPlaying())
            {
                continue;
            }

            wrapper->stop();
            wrapper->set(channel);
            return wrapper;
        }

        SoundChannel* wrapper = new SoundChannel();
        wrapper->set(channel);
        soundChannels.push_back(wrapper);
        channels.push_back(wrapper);
        next_chan = 0;
        return wrapper;
    }

    class StreamChannel : public StaticChannel
    {
    public:
        StreamChannel(FMOD_SYSTEM* owner, FMOD_SOUND* sound)
            : system(owner), stream(sound), channel(0)
        {
        }

        ~StreamChannel()
        {
            stop();
            if (stream) FMOD_Sound_Release(stream);
        }

        bool start()
        {
            stop();
            if (!system || !stream) return false;

            FMOD_CHANNEL* newChannel = 0;
            if (FMOD_System_PlaySound(system, stream, 0, 0, &newChannel) != FMOD_OK || !newChannel)
                return false;

            channel = newChannel;
            return true;
        }

        void play()
        {
            start();
        }

        void stop()
        {
            if (channel)
            {
                FMOD_Channel_Stop(channel);
                channel = 0;
            }
        }

        void setPaused(bool paused)
        {
            if (channel) FMOD_Channel_SetPaused(channel, paused ? 1 : 0);
        }

        void setPitch(int pitch)
        {
            if (channel) FMOD_Channel_SetFrequency(channel, static_cast<float>(pitch));
        }

        void setVolume(float volume)
        {
            if (channel) FMOD_Channel_SetVolume(channel, clampVolume(volume));
        }

        void setPan(float pan)
        {
            if (channel) FMOD_Channel_SetPan(channel, clampPan(pan));
        }

        void set3d(const float pos[3], const float vel[3])
        {
            if (!channel) return;
            const FMOD_VECTOR position = makeVector(pos);
            const FMOD_VECTOR velocity = makeVector(vel);
            FMOD_Channel_Set3DAttributes(channel, &position, &velocity);
        }

        bool isPlaying()
        {
            if (!channel) return false;
            FMOD_BOOL playing = 0;
            return FMOD_Channel_IsPlaying(channel, &playing) == FMOD_OK && playing != 0;
        }

        bool isValid() const { return channel != 0; }

    private:
        FMOD_SYSTEM* system;
        FMOD_SOUND* stream;
        FMOD_CHANNEL* channel;
    };

    class CDChannel : public gxChannel
    {
    public:
        explicit CDChannel(gxRuntime* owner)
            : runtime(owner), deviceId(0), trackCount(0), track(0),
              mode(gxAudio::CD_MODE_ONCE), playing(false), paused(false)
        {
        }

        ~CDChannel()
        {
            stop();
            closeDevice();
        }

        bool play(int requestedTrack, int requestedMode)
        {
            if (!openDevice()) return false;
            stop();

            if (requestedTrack < 1 || requestedTrack > 255) return false;

            DWORD mediaPresent = 0;
            DWORD count = 0;
            if (!queryStatus(MCI_STATUS_MEDIA_PRESENT, 0, 0, mediaPresent) || !mediaPresent)
                return false;
            if (!queryStatus(MCI_STATUS_NUMBER_OF_TRACKS, 0, 0, count))
                return false;
            if (requestedTrack > static_cast<int>(count)) return false;
            if (!isAudioTrack(requestedTrack)) return false;

            trackCount = static_cast<int>(count);
            track = requestedTrack;
            mode = requestedMode;
            if (mode != gxAudio::CD_MODE_LOOP && mode != gxAudio::CD_MODE_ALL)
                mode = gxAudio::CD_MODE_ONCE;

            return startPlayback();
        }

        bool handleNotify(unsigned int status, unsigned int notifiedDevice)
        {
            if (!deviceId || notifiedDevice != static_cast<unsigned int>(deviceId))
                return false;

            // Stop/new-track commands cancel an earlier MCI notification. Ignore
            // those stale callbacks so they cannot overwrite a newer play request.
            if (status == MCI_NOTIFY_ABORTED || status == MCI_NOTIFY_SUPERSEDED)
                return true;

            if (status == MCI_NOTIFY_SUCCESSFUL)
            {
                if (playing && !paused && mode == gxAudio::CD_MODE_LOOP && startPlayback())
                    return true;
                playing = false;
                paused = false;
                return true;
            }

            if (status == MCI_NOTIFY_FAILURE)
            {
                playing = false;
                paused = false;
                return true;
            }

            return true;
        }

        void stop()
        {
            if (deviceId && playing)
                mciSendCommandA(deviceId, MCI_STOP, MCI_WAIT, 0);
            playing = false;
            paused = false;
        }

        void setPaused(bool value)
        {
            if (!deviceId || !playing || paused == value) return;

            const UINT command = value ? MCI_PAUSE : MCI_RESUME;
            if (mciSendCommandA(deviceId, command, MCI_WAIT, 0) == 0)
                paused = value;
        }

        void setPitch(int) {}

        void setVolume(float)
        {
            // The Windows MCI CD-audio command set has no per-drive volume control.
        }

        void setPan(float) {}
        void set3d(const float[3], const float[3]) {}

        bool isPlaying()
        {
            if (!deviceId || !playing) return false;
            if (paused) return true;

            DWORD currentMode = 0;
            if (!queryStatus(MCI_STATUS_MODE, 0, 0, currentMode))
            {
                playing = false;
                paused = false;
                return false;
            }

            if (currentMode == MCI_MODE_PLAY) return true;
            if (currentMode == MCI_MODE_PAUSE)
            {
                paused = true;
                return true;
            }

            playing = false;
            paused = false;
            return false;
        }

    private:
        bool openDevice()
        {
            if (deviceId) return true;

            MCI_OPEN_PARMSA openParams = {};
            openParams.lpstrDeviceType = "cdaudio";
            if (mciSendCommandA(0, MCI_OPEN,
                MCI_OPEN_TYPE | MCI_WAIT,
                reinterpret_cast<DWORD_PTR>(&openParams)) != 0)
                return false;

            deviceId = openParams.wDeviceID;

            MCI_SET_PARMS setParams = {};
            setParams.dwTimeFormat = MCI_FORMAT_TMSF;
            if (mciSendCommandA(deviceId, MCI_SET,
                MCI_SET_TIME_FORMAT | MCI_WAIT,
                reinterpret_cast<DWORD_PTR>(&setParams)) != 0)
            {
                closeDevice();
                return false;
            }

            return true;
        }

        void closeDevice()
        {
            if (deviceId)
                mciSendCommandA(deviceId, MCI_CLOSE, MCI_WAIT, 0);
            deviceId = 0;
            trackCount = 0;
        }

        bool queryStatus(DWORD item, DWORD extraFlags, DWORD trackNumber, DWORD& value) const
        {
            if (!deviceId) return false;

            MCI_STATUS_PARMS statusParams = {};
            statusParams.dwItem = item;
            statusParams.dwTrack = trackNumber;
            const DWORD flags = MCI_STATUS_ITEM | extraFlags | MCI_WAIT;
            if (mciSendCommandA(deviceId, MCI_STATUS, flags,
                reinterpret_cast<DWORD_PTR>(&statusParams)) != 0)
                return false;

            value = statusParams.dwReturn;
            return true;
        }

        bool isAudioTrack(int requestedTrack) const
        {
            DWORD trackType = 0;
            return queryStatus(MCI_CDA_STATUS_TYPE_TRACK, MCI_TRACK,
                static_cast<DWORD>(requestedTrack), trackType) &&
                trackType == MCI_CDA_TRACK_AUDIO;
        }

        bool startPlayback()
        {
            if (!deviceId || track < 1 || track > trackCount) return false;

            MCI_PLAY_PARMS playParams = {};
            playParams.dwFrom = MCI_MAKE_TMSF(static_cast<BYTE>(track), 0, 0, 0);
            DWORD flags = MCI_FROM;

            // ONCE and LOOP stop at the next track boundary. ALL omits MCI_TO
            // and therefore continues from the selected track to the disc end.
            if (mode != gxAudio::CD_MODE_ALL && track < trackCount)
            {
                playParams.dwTo = MCI_MAKE_TMSF(static_cast<BYTE>(track + 1), 0, 0, 0);
                flags |= MCI_TO;
            }

            if (runtime && runtime->hwnd)
            {
                playParams.dwCallback = reinterpret_cast<DWORD_PTR>(runtime->hwnd);
                flags |= MCI_NOTIFY;
            }

            if (mciSendCommandA(deviceId, MCI_PLAY, flags,
                reinterpret_cast<DWORD_PTR>(&playParams)) != 0)
            {
                playing = false;
                paused = false;
                return false;
            }

            playing = true;
            paused = false;
            return true;
        }

        gxRuntime* runtime;
        MCIDEVICEID deviceId;
        int trackCount;
        int track;
        int mode;
        bool playing;
        bool paused;
    };

    static CDChannel* cdChannel = 0;

}

gxAudio::gxAudio(gxRuntime* r) : runtime(r), system(0)
{
    FMOD_RESULT result = FMOD_System_Create(&system, FMOD_VERSION);
    if (result != FMOD_OK || !system)
    {
        if (system) FMOD_System_Release(system);
        system = 0;
        return;
    }

    result = FMOD_System_SetSoftwareFormat(system, 44100, FMOD_SPEAKERMODE_STEREO, 0);
    if (result == FMOD_OK)
        result = FMOD_System_Init(system, 1024, FMOD_INIT_NORMAL, 0);

    if (result != FMOD_OK)
    {
        FMOD_System_Close(system);
        FMOD_System_Release(system);
        system = 0;
        return;
    }

    if (FMOD_System_Set3DNumListeners(system, 1) != FMOD_OK ||
        FMOD_System_Set3DSettings(system, 1.0f, 1.0f, 1.0f) != FMOD_OK)
    {
        FMOD_System_Close(system);
        FMOD_System_Release(system);
        system = 0;
        return;
    }

    sound_set.clear();
    channels.clear();
    songs.clear();
    soundChannels.clear();
    soundChannels.resize(4096, 0);
    next_chan = 0;
    cdChannel = new CDChannel(runtime);
    channels.push_back(cdChannel);
}

bool gxAudio::isInitialized() const
{
    return system != 0;
}

gxAudio::~gxAudio()
{
    for (size_t i = 0; i < channels.size(); ++i)
        delete channels[i];
    channels.clear();
    cdChannel = 0;
    songs.clear();
    soundChannels.clear();

    while (!sound_set.empty())
    {
        gxSound* sound = *sound_set.begin();
        sound_set.erase(sound_set.begin());
        delete sound;
    }

    if (system)
    {
        FMOD_System_Close(system);
        FMOD_System_Release(system);
        system = 0;
    }
}

gxChannel* gxAudio::play(gxAudioSample* sample)
{
    if (!system || !sample) return 0;

    FMOD_CHANNEL* channel = 0;
    if (FMOD_System_PlaySound(system, sample, 0, 1, &channel) != FMOD_OK || !channel)
        return 0;

    return allocSoundChannel(channel);
}

gxChannel* gxAudio::play3d(gxAudioSample* sample, const float pos[3], const float vel[3])
{
    if (!system || !sample) return 0;

    FMOD_CHANNEL* channel = 0;
    if (FMOD_System_PlaySound(system, sample, 0, 1, &channel) != FMOD_OK || !channel)
        return 0;

    const FMOD_VECTOR position = makeVector(pos);
    const FMOD_VECTOR velocity = makeVector(vel);
    if (FMOD_Channel_Set3DAttributes(channel, &position, &velocity) != FMOD_OK)
    {
        FMOD_Channel_Stop(channel);
        return 0;
    }

    return allocSoundChannel(channel);
}

void gxAudio::pause() {}
void gxAudio::resume() {}

gxSound* gxAudio::loadSound(const std::string& filename, bool use_3d)
{
    if (!system) return 0;

    const FMOD_MODE mode = FMOD_CREATESAMPLE |
        (use_3d ? (FMOD_3D | FMOD_3D_LINEARROLLOFF) : FMOD_2D);

    FMOD_SOUND* sample = 0;
    if (FMOD_System_CreateSound(system, filename.c_str(), mode, 0, &sample) != FMOD_OK || !sample)
        return 0;

    gxSound* sound = new gxSound(this, sample);
    sound_set.insert(sound);
    return sound;
}

gxSound* gxAudio::verifySound(gxSound* sound)
{
    return sound_set.count(sound) ? sound : 0;
}

void gxAudio::freeSound(gxSound* sound)
{
    if (sound_set.erase(sound)) delete sound;
}

void gxAudio::setPaused(bool paused)
{
    if (!system) return;
    FMOD_CHANNELGROUP* master = 0;
    if (FMOD_System_GetMasterChannelGroup(system, &master) == FMOD_OK && master)
        FMOD_ChannelGroup_SetPaused(master, paused ? 1 : 0);
}

void gxAudio::setVolume(float volume)
{
    if (!system) return;
    FMOD_CHANNELGROUP* master = 0;
    if (FMOD_System_GetMasterChannelGroup(system, &master) == FMOD_OK && master)
        FMOD_ChannelGroup_SetVolume(master, clampVolume(volume));
}

void gxAudio::set3dOptions(float roll, float dopp, float dist)
{
    if (system) FMOD_System_Set3DSettings(system, dopp, dist, roll);
}

void gxAudio::set3dListener(const float pos[3], const float vel[3], const float forward[3], const float up[3])
{
    if (!system) return;

    const FMOD_VECTOR position = makeVector(pos);
    const FMOD_VECTOR velocity = makeVector(vel);
    const FMOD_VECTOR direction = makeVector(forward);
    const FMOD_VECTOR upVector = makeVector(up);

    FMOD_System_Set3DListenerAttributes(system, 0, &position, &velocity, &direction, &upVector);
    FMOD_System_Update(system);
}

gxChannel* gxAudio::playFile(const std::string& filename, bool use_3d, int mode)
{
    if (!system) return 0;

    std::string key = filename;
    std::transform(key.begin(), key.end(), key.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::map<std::string, StaticChannel*>::iterator found = songs.find(key);
    if (found != songs.end())
    {
        found->second->play();
        return found->second;
    }

    // FMOD 3.x FSOUND_LOOP_NORMAL is bit 0x00000002. Preserve that
    // public PlayMusic flag while translating to the FMOD Core mode flags.
    FMOD_MODE streamMode = FMOD_CREATESTREAM |
        (use_3d ? (FMOD_3D | FMOD_3D_LINEARROLLOFF) : FMOD_2D);
    streamMode |= (mode & 0x00000002) ? FMOD_LOOP_NORMAL : FMOD_LOOP_OFF;

    FMOD_SOUND* stream = 0;
    if (FMOD_System_CreateStream(system, filename.c_str(), streamMode, 0, &stream) != FMOD_OK || !stream)
        return 0;

    StreamChannel* channel = new StreamChannel(system, stream);
    if (!channel->start())
    {
        delete channel;
        return 0;
    }

    channels.push_back(channel);
    songs[key] = channel;
    return channel;
}

gxChannel* gxAudio::playCDTrack(int track, int mode)
{
    if (!cdChannel || !cdChannel->play(track, mode)) return 0;
    return cdChannel;
}

bool gxAudio::handleCDNotify(unsigned int status, unsigned int deviceId)
{
    return cdChannel ? cdChannel->handleNotify(status, deviceId) : false;
}
