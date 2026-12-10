
#ifndef GXAUDIO_H
#define GXAUDIO_H

#include <string>

#include "gxsound.h"

class gxRuntime;
#if defined(_WIN64)
struct FMOD_SYSTEM;
#endif

class gxAudio{
public:
	gxRuntime *runtime;

	gxAudio( gxRuntime *runtime );
#if defined(_WIN64)
    bool isInitialized() const;
    bool handleCDNotify(unsigned int status, unsigned int deviceId);
#endif
	~gxAudio();

	gxChannel *play( gxAudioSample *sample );
	gxChannel *play3d( gxAudioSample *sample,const float pos[3],const float vel[3] );

	void pause();
	void resume();

private:
#if defined(_WIN64)
    FMOD_SYSTEM *system;
#endif

	/***** GX INTERFACE *****/
public:
	enum{
		CD_MODE_ONCE=1,CD_MODE_LOOP,CD_MODE_ALL
	};

	gxSound *loadSound( const std::string &filename,bool use_3d );
	gxSound *verifySound( gxSound *sound );
	void freeSound( gxSound *sound );

	void setPaused( bool paused );	//master pause
	void setVolume( float volume );	//master volume

	void set3dOptions( float roll,float dopp,float dist );

	void set3dListener( const float pos[3],const float vel[3],const float forward[3],const float up[3] );

	gxChannel *playCDTrack( int track,int mode );
	gxChannel *playFile( const std::string &filename,bool use_3d, int mode );
};

#endif