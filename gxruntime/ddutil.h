
#ifndef DDUTIL_H
#define DDUTIL_H

#include "gxlegacy_dx7.h"

#include <string>
#include <string.h>

class gxGraphics;
typedef IDirectDrawSurface7 ddSurf;

struct ddUtil{

	static void buildMipMaps( ddSurf *surf );
	static void copy( ddSurf *dest,int dx,int dy,int dw,int dh,ddSurf *src,int sx,int sy,int sw,int sh );
	static ddSurf *loadSurface( const std::string &f,int flags,gxGraphics *gfx );
	static ddSurf *createSurface( int width,int height,int flags,gxGraphics *gfx );
};

class PixelFormat{
	int depth,pitch;
	unsigned amask,rmask,gmask,bmask,argbfill;
	unsigned char ashr,ashl,rshr,rshl,gshr,gshl,bshr,bshl;
	typedef void (_fastcall *Plot)(void *pix,unsigned argb);
	typedef unsigned (_fastcall *Point)(void *pix);
	Plot plot;
	Point point;

	char *plot_code,*point_code;

public:
	PixelFormat():plot_code(0){
	}

	PixelFormat( const DDPIXELFORMAT &pf ):plot_code(0){
		setFormat( pf );
	}

	~PixelFormat();

	void setFormat( const DDPIXELFORMAT &pf );

	int getDepth()const{
		return depth; 
	}
	int getPitch()const{ 
		return pitch; 
	}
	unsigned fromARGB( unsigned n )const{
		return ( (n>>ashr<<ashl)&amask ) | ( (n>>rshr<<rshl)&rmask ) | ( (n>>gshr<<gshl)&gmask ) | ( (n>>bshr<<bshl)&bmask );
	}
	unsigned toARGB( unsigned n )const{
		return ( (n&amask)>>ashl<<ashr ) | ( (n&rmask)>>rshl<<rshr ) | ( (n&gmask)>>gshl<<gshr ) | ( (n&bmask)>>bshl<<bshr ) | argbfill;
	}
	void setPixel( void *p,unsigned n )const{
#if defined(_WIN64)
		const unsigned value=fromARGB(n);
		unsigned char *dst=(unsigned char*)p;
		switch( depth ){
		case 16:{ unsigned short v=(unsigned short)value; memcpy(dst,&v,sizeof(v)); break; }
		case 24: dst[0]=(unsigned char)value; dst[1]=(unsigned char)(value>>8); dst[2]=(unsigned char)(value>>16); break;
		case 32: memcpy(dst,&value,sizeof(value)); break;
		default: dst[0]=(unsigned char)value; break;
		}
#else
		plot(p,n);
#endif
	}
	unsigned getPixel( void *p )const{
#if defined(_WIN64)
		const unsigned char *src=(const unsigned char*)p;
		unsigned value=0;
		switch( depth ){
		case 16:{ unsigned short v=0; memcpy(&v,src,sizeof(v)); value=v; break; }
		case 24: value=(unsigned)src[0]|((unsigned)src[1]<<8)|((unsigned)src[2]<<16); break;
		case 32: memcpy(&value,src,sizeof(value)); break;
		default: value=src[0]; break;
		}
		return toARGB(value);
#else
		return point(p);
#endif
	}
};

#endif