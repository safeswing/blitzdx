#include "std.h"
#include "gxlegacy_dx7.h"
#include "gxmesh.h"
#include "gxgraphics.h"

#include "gxruntime.h"

extern gxRuntime *gx_runtime;

static volatile LONG gxMeshNextUniqueId=0;

gxMesh::gxMesh( gxGraphics *g,IDirect3DVertexBuffer7 *vs,WORD *is,int max_vs,int max_ts ):
graphics(g),vertex_buff(vs),vertex_data(0),tri_indices(is),max_verts(max_vs),max_tris(max_ts),
mesh_dirty(false),dirty_first_vertex(0),dirty_last_vertex(-1),locked_verts(0),
unique_id((unsigned long long)(unsigned long)InterlockedIncrement(&gxMeshNextUniqueId)),revision(0){
	if( max_verts>0 ){
		vertex_data=d_new gxMeshVertex[max_verts];
		memset( vertex_data,0,sizeof(gxMeshVertex)*max_verts );
		markAllVerticesDirty();
	}
	if( tri_indices && max_tris>0 ) memset( tri_indices,0,sizeof(WORD)*max_tris*3 );
}

gxMesh::~gxMesh(){
	// No upload is needed while destroying the mesh. Drop the CPU lock before
	// releasing the Direct3D 7 buffer.
	locked_verts=0;
	if( vertex_buff ) vertex_buff->Release();
	delete[] vertex_data;
	delete[] tri_indices;
}

void gxMesh::markVertexDirty( int n ){
	if( n<0 || n>=max_verts ) return;
	++revision;
	if( !revision ) revision=1;
	if( !mesh_dirty ){
		dirty_first_vertex=n;
		dirty_last_vertex=n;
		mesh_dirty=true;
		return;
	}
	if( n<dirty_first_vertex ) dirty_first_vertex=n;
	if( n>dirty_last_vertex ) dirty_last_vertex=n;
}

void gxMesh::markAllVerticesDirty(){
	if( max_verts<=0 ) return;
	++revision;
	if( !revision ) revision=1;
	dirty_first_vertex=0;
	dirty_last_vertex=max_verts-1;
	mesh_dirty=true;
}

bool gxMesh::uploadVertices(){
	if( !mesh_dirty ) return true;
	if( !vertex_buff || !vertex_data || max_verts<=0 ) return false;

	int first=dirty_first_vertex;
	int count=dirty_last_vertex-first+1;
	if( first<0 || count<=0 || first+count>max_verts ){
		markAllVerticesDirty();
		first=0;
		count=max_verts;
	}

	DWORD flags=DDLOCK_WAIT|DDLOCK_WRITEONLY;
	// Older DirectDraw runtimes need the legacy discard/no-overwrite hint.
	// A complete rewrite may discard; a partial update must preserve the rest.
	if( graphics && graphics->runtime && graphics->runtime->osinfo.dwMajorVersion<6 ){
		if( first==0 && count==max_verts ) flags|=DDLOCK_DISCARDCONTENTS;
		else flags|=DDLOCK_NOOVERWRITE;
	}

	gxMeshVertex *gpu_vertices=0;
	if( vertex_buff->Lock( flags,(void**)&gpu_vertices,0 )<0 ) return false;
	if( !gpu_vertices ){
		vertex_buff->Unlock();
		return false;
	}
	memcpy( gpu_vertices+first,vertex_data+first,sizeof(gxMeshVertex)*count );
	if( vertex_buff->Unlock()<0 ) return false;

	mesh_dirty=false;
	dirty_first_vertex=0;
	dirty_last_vertex=-1;
	return true;
}

bool gxMesh::lock( bool all ){
	if( locked_verts ) return true;
	if( !vertex_data || max_verts<=0 ) return false;
	locked_verts=vertex_data;
	if( all ) markAllVerticesDirty();
	return true;
}

void gxMesh::unlock(){
	if( !locked_verts ) return;
	locked_verts=0;

	// The DX12 backend consumes vertex_data and tri_indices directly when it
	// builds its cached native mesh buffers. DX12-created gxMesh objects have
	// no legacy DX7 vertex buffer, so uploadVertices() cannot succeed for them.
	// Leaving mesh_dirty set makes Surface::getMesh() rebuild the same geometry
	// on every frame, continually changing the revision and defeating the DX12
	// mesh-buffer cache. All edits have already advanced revision through
	// markVertexDirty()/markAllVerticesDirty()/setTriangle(), so mark this CPU
	// copy clean once the write lock is released.
	if( graphics && graphics->runtime &&
		graphics->runtime->getActiveRenderer()==GX_RENDERER_DIRECTX12 ){
		mesh_dirty=false;
		dirty_first_vertex=0;
		dirty_last_vertex=-1;
		return;
	}

	// Legacy DirectX 7 still uploads the changed range into its vertex buffer.
	uploadVertices();
}

void gxMesh::backup(){
	unlock();
}

void gxMesh::restore(){
	// Direct3D 7 may have lost its vertex-buffer contents. The CPU copy is
	// authoritative, so mark the entire mesh for upload on its next use.
	if( locked_verts ) locked_verts=0;
	markAllVerticesDirty();
}

void gxMesh::render( int first_vert,int vert_cnt,int first_tri,int tri_cnt ){
	unlock();
	if( !uploadVertices() ) return;
	if( !graphics || !graphics->dir3dDev || !vertex_buff || !tri_indices ) return;
	if( first_vert<0 || vert_cnt<0 || first_vert>max_verts || vert_cnt>max_verts-first_vert ) return;
	if( first_tri<0 || tri_cnt<0 || first_tri>max_tris || tri_cnt>max_tris-first_tri ) return;
	if( !vert_cnt || !tri_cnt ) return;

	graphics->dir3dDev->DrawIndexedPrimitiveVB(
		D3DPT_TRIANGLELIST,
		vertex_buff,first_vert,vert_cnt,
		tri_indices+first_tri*3,tri_cnt*3,0 );
}
