
#ifndef BRUSH_H
#define BRUSH_H

#include "geom.h"
#include "texture.h"

class Brush{
public:
	Brush();
	Brush( const Brush &t );
	Brush( const Brush &a,const Brush &b );
	~Brush();

	Brush &operator=( const Brush &t );

	void setColor( const Vector &color );
	void setAlpha( float alpha );
	void setShininess( float shininess );
	void setRoughness( float roughness );
	void setMetallic( float metallic );
	void setDirect12PBR( bool enabled );
	void setDirect12Map( int mapType,const Texture &texture,int frame,float intensity,int channel=0 );
	void setBlend( int blend );
	void setFX( int fx );
	void setTexture( int index,const Texture &t,int frame );

	const Vector &getColor()const;
	float getAlpha()const;
	float getShininess()const;
	float getRoughness()const;
	float getMetallic()const;
	int getBlend()const;
	int getFX()const;
	Texture getTexture( int index )const;

	const gxScene::RenderState &getRenderState()const;

	bool operator<( const Brush &b )const;

private:
	struct Rep;
	mutable Rep *rep;

	Rep *write()const;
};

#endif
