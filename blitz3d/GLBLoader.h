#ifndef GLB_LOADER_H
#define GLB_LOADER_H

#include "meshloader.h"

class GLBLoader : public MeshLoader{
public:
	MeshModel *load( const string &file,const Transform &conversion,int hint );
};

#endif
