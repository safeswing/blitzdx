#ifndef GXMESH_H
#define GXMESH_H

#include <windows.h>
#include <string.h>

struct IDirect3DVertexBuffer7; // Opaque legacy upload buffer; never exposed by the mesh data API.
class gxGraphics;

// Renderer-neutral CPU representation of a Blitz3D mesh vertex.
// Keep the legacy GX field layout so existing mesh writers retain their
// position/normal/color/two-UV-channel semantics.
struct gxMeshVertex{
	float coords[3];
	float normal[3];
	unsigned argb;
	float tex_coords[4];
};

static_assert(sizeof(gxMeshVertex)==44, "gxMeshVertex layout must remain 44 bytes");

class gxMesh{
public:

	gxMesh( gxGraphics *graphics,IDirect3DVertexBuffer7 *verts,WORD *indicies,int max_verts,int max_tris );
	~gxMesh();

	int maxVerts()const{ return max_verts; }
	int maxTris()const{ return max_tris; }

	bool dirty()const{ return mesh_dirty; }
	bool isLocked()const{ return locked_verts!=0; }
	unsigned long long getUniqueId()const{ return unique_id; }
	unsigned long getRevision()const{ return revision; }

	// Read-only canonical geometry access for non-DX7 renderer backends.
	// A consumer should check isLocked() before reading vertices.
	const gxMeshVertex *getVertexData()const{ return vertex_data; }
	const WORD *getIndexData()const{ return tri_indices; }
	int getVertexStride()const{ return sizeof(gxMeshVertex); }
	int getIndexCount()const{ return max_tris*3; }

	void render( int first_vert,int vert_cnt,int first_tri,int tri_cnt );

	void backup();
	void restore();

private:
	gxGraphics *graphics;
	IDirect3DVertexBuffer7 *vertex_buff;
	gxMeshVertex *vertex_data;
	WORD *tri_indices;

	int max_verts,max_tris;
	bool mesh_dirty;
	int dirty_first_vertex,dirty_last_vertex;
	gxMeshVertex *locked_verts;
	unsigned long long unique_id;
	unsigned long revision;

	void markVertexDirty( int n );
	void markAllVerticesDirty();
	bool uploadVertices();

	/***** GX INTERFACE *****/
public:
	bool lock( bool all );
	void unlock();

	//VERY NAUGHTY!!!!
	void setVertex( int n,const void *v ){
		if( !locked_verts || n<0 || n>=max_verts || !v ) return;
		memcpy( locked_verts+n,v,sizeof(gxMeshVertex) );
		markVertexDirty( n );
	}
	void setVertex( int n,const float coords[3],const float normal[3],const float tex_coords[2][2] ){
		if( !locked_verts || n<0 || n>=max_verts || !coords || !normal || !tex_coords ) return;
		gxMeshVertex *t=locked_verts+n;
		memcpy( t->coords,coords,12 );
		memcpy( t->normal,normal,12 );
		t->argb=0xffffffff;
		memcpy( t->tex_coords,tex_coords,16 );
		markVertexDirty( n );
	}
	void setVertex( int n,const float coords[3],const float normal[3],unsigned argb,const float tex_coords[2][2] ){
		if( !locked_verts || n<0 || n>=max_verts || !coords || !normal || !tex_coords ) return;
		gxMeshVertex *t=locked_verts+n;
		memcpy( t->coords,coords,12 );
		memcpy( t->normal,normal,12 );
		t->argb=argb;
		memcpy( t->tex_coords,tex_coords,16 );
		markVertexDirty( n );
	}
	void setTriangle( int n,int v0,int v1,int v2 ){
		if( !tri_indices || n<0 || n>=max_tris ) return;
		if( v0<0 || v0>=max_verts || v0>65535 ||
			v1<0 || v1>=max_verts || v1>65535 ||
			v2<0 || v2>=max_verts || v2>65535 ) return;
		tri_indices[n*3]=(WORD)v0;
		tri_indices[n*3+1]=(WORD)v1;
		tri_indices[n*3+2]=(WORD)v2;
		++revision;
		if( !revision ) revision=1;
	}
};

#endif
