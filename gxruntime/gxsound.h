
#ifndef GXSOUND_H
#define GXSOUND_H

#include "gxchannel.h"

class gxAudio;
#if defined(_WIN64)
struct FMOD_SOUND;
typedef FMOD_SOUND gxAudioSample;
#else
struct FSOUND_SAMPLE;
typedef FSOUND_SAMPLE gxAudioSample;
#endif

class gxSound{
public:
	gxAudio *audio;

	gxSound( gxAudio *audio,gxAudioSample *sample );
	~gxSound();

private:
	bool defs_valid;
	#if defined(_WIN64)
    float def_freq,def_vol,def_pan;
    int def_pri;
#else
    int def_freq,def_vol,def_pan,def_pri;
#endif
	gxAudioSample *sample;
	float pos[3],vel[3];

	void setDefaults();

	/***** GX INTERFACE *****/
public:
	//actions
	gxChannel *play();
	gxChannel *play3d( const float pos[3],const float vel[3] );

	//modifiers
	void setLoop( bool loop );
	void setPitch( int hertz );
	void setVolume( float volume );
	void setPan( float pan );
};

#endif
