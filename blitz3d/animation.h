
#ifndef ANIMATION_H
#define ANIMATION_H

#include <list>

#include "geom.h"

class Animation{
public:
	Animation();
	Animation( const Animation &t );
	Animation( const Animation &t,int first,int last );
	~Animation();

	Animation &operator=( const Animation &t );

	void setScaleKey( int frame,const Vector &q,bool step=false );
	void setPositionKey( int frame,const Vector &p,bool step=false );
	void setRotationKey( int frame,const Quat &q,bool step=false );

	int numScaleKeys()const;
	int numRotationKeys()const;
	int numPositionKeys()const;

	Vector getScale( float time )const;
	Vector getPosition( float time )const;
	Quat getRotation( float time )const;

private:
	struct Rep;
	Rep *rep;

	Rep *write();
};

#endif
