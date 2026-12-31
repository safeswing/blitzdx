#include "std.h"
#include "GLBLoader.h"
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#include "meshmodel.h"
#include "pivot.h"
#include "animator.h"
#include "cachedtexture.h"

#if defined(_WIN64)
#include "../freeimage/Dist/x64/FreeImage.h"
#else
#include "../freeimage/FreeImage.h"
#endif

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <stdint.h>

namespace{
	const int GLB_ANIMATION_FPS=30;
	const size_t GLB_MAX_SURFACE_VERTICES=65536;

	static void reportGLBError( const string &file,const string &message ){
		string text="GLBLoader: "+file+": "+message+"\r\n";
		OutputDebugStringA(text.c_str());
	}

	static string numberString( size_t value ){
		ostringstream out;
		out<<value;
		return out.str();
	}

	static string nodeName( const cgltf_node *node,size_t index,const map<string,int> &nameCounts ){
		string name=node && node->name && node->name[0] ? node->name : "node_"+numberString(index);
		map<string,int>::const_iterator it=nameCounts.find(name);
		if( it!=nameCounts.end() && it->second>1 ) name+="#"+numberString(index);
		return name;
	}

	static Transform fromGLTFMatrix( const cgltf_float matrix[16] ){
		return Transform(
			Matrix(
				Vector(matrix[0],matrix[1],matrix[2]),
				Vector(matrix[4],matrix[5],matrix[6]),
				Vector(matrix[8],matrix[9],matrix[10])
			),
			Vector(matrix[12],matrix[13],matrix[14])
		);
	}

	static Transform convertTransform( const Transform &conversion,const Transform &value ){
		Transform inverseConversion=-conversion;
		return conversion*value*inverseConversion;
	}

	static bool readFloatValues( const cgltf_accessor *accessor,size_t index,float *values,size_t count ){
		if( !accessor || !values || index>=accessor->count || cgltf_num_components(accessor->type)<count ) return false;
		return cgltf_accessor_read_float(accessor,index,values,count)!=0;
	}

	static bool readUIntValues( const cgltf_accessor *accessor,size_t index,unsigned *values,size_t count ){
		if( !accessor || !values || index>=accessor->count || cgltf_num_components(accessor->type)<count ) return false;
		return cgltf_accessor_read_uint(accessor,index,values,count)!=0;
	}

	static unsigned packColor( const float *rgba ){
		unsigned r=(unsigned)(max(0.0f,min(1.0f,rgba[0]))*255.0f+0.5f);
		unsigned g=(unsigned)(max(0.0f,min(1.0f,rgba[1]))*255.0f+0.5f);
		unsigned b=(unsigned)(max(0.0f,min(1.0f,rgba[2]))*255.0f+0.5f);
		unsigned a=(unsigned)(max(0.0f,min(1.0f,rgba[3]))*255.0f+0.5f);
		return (a<<24)|(r<<16)|(g<<8)|b;
	}

	struct TextureSource{
		string file;
		vector<unsigned> pixels;
		int width,height,flags;
		bool hasPixels,valid;
		TextureSource():width(0),height(0),flags(0),hasPixels(false),valid(false){}
	};

	static bool decodeBase64( const string &text,vector<unsigned char> &out ){
		static const signed char invalid=-1;
		static signed char table[256];
		static bool initialized=false;
		if( !initialized ){
			memset(table,invalid,sizeof(table));
			const char *alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			for( int i=0;i<64;++i ) table[(unsigned char)alphabet[i]]=(signed char)i;
			initialized=true;
		}
		out.clear();
		unsigned accumulator=0;
		int bits=0;
		for( size_t i=0;i<text.size();++i ){
			unsigned char c=(unsigned char)text[i];
			if( c=='=' ) break;
			if( c==' ' || c=='\r' || c=='\n' || c=='\t' ) continue;
			if( table[c]<0 ) return false;
			accumulator=(accumulator<<6)|(unsigned char)table[c];
			bits+=6;
			if( bits>=8 ){
				bits-=8;
				out.push_back((unsigned char)(accumulator>>bits));
			}
		}
		return !out.empty();
	}

	static bool decodeImageBytes( const unsigned char *bytes,size_t size,int expectedFormat,int &width,int &height,vector<unsigned> &pixels ){
		if( !bytes || !size || size>0xffffffffu ) return false;
		static bool freeImageInitialized=false;
		if( !freeImageInitialized ){
			FreeImage_Initialise(FALSE);
			freeImageInitialized=true;
		}
		FIMEMORY *memory=FreeImage_OpenMemory(const_cast<BYTE*>(bytes),(DWORD)size);
		if( !memory ) return false;
		FREE_IMAGE_FORMAT format=FreeImage_GetFileTypeFromMemory(memory,0);
		if( format==FIF_UNKNOWN ) format=(FREE_IMAGE_FORMAT)expectedFormat;
		FIBITMAP *source=format==FIF_UNKNOWN ? 0 : FreeImage_LoadFromMemory(format,memory,0);
		FreeImage_CloseMemory(memory);
		if( !source ) return false;
		bool hasAlpha=FreeImage_GetBPP(source)==32 || FreeImage_IsTransparent(source);
		FIBITMAP *bitmap=FreeImage_ConvertTo32Bits(source);
		if( bitmap ) FreeImage_Unload(source);
		else bitmap=source;
		width=(int)FreeImage_GetWidth(bitmap);
		height=(int)FreeImage_GetHeight(bitmap);
		if( width<=0 || height<=0 || (size_t)width*(size_t)height>100000000u ){
			FreeImage_Unload(bitmap);
			return false;
		}
		pixels.resize((size_t)width*(size_t)height);
		for( int y=0;y<height;++y ){
			BYTE *row=FreeImage_GetScanLine(bitmap,height-1-y);
			if( !row ){
				FreeImage_Unload(bitmap);
				pixels.clear();
				return false;
			}
			for( int x=0;x<width;++x ){
				const BYTE *p=row+x*4;
				unsigned alpha=hasAlpha ? p[3] : 255;
				pixels[(size_t)y*(size_t)width+(size_t)x]=(alpha<<24)|(p[2]<<16)|(p[1]<<8)|p[0];
			}
		}
		FreeImage_Unload(bitmap);
		return true;
	}

	static int imageFormatFromMime( const char *mime ){
		if( !mime ) return FIF_UNKNOWN;
		if( strcmp(mime,"image/png")==0 ) return FIF_PNG;
		if( strcmp(mime,"image/jpeg")==0 || strcmp(mime,"image/jpg")==0 ) return FIF_JPEG;
		return FIF_UNKNOWN;
	}

	static int textureFlags( const cgltf_sampler *sampler ){
		int flags=gxCanvas::CANVAS_TEX_RGB|gxCanvas::CANVAS_TEX_ALPHA|gxCanvas::CANVAS_TEX_MIPMAP;
		if( !sampler || sampler->mag_filter!=cgltf_filter_type_nearest ) flags|=gxCanvas::CANVAS_TEX_BILINEAR;
		else flags|=gxCanvas::CANVAS_TEX_POINT;
		if( sampler ){
			if( sampler->wrap_s==cgltf_wrap_mode_clamp_to_edge ) flags|=gxCanvas::CANVAS_TEX_CLAMPU;
			if( sampler->wrap_t==cgltf_wrap_mode_clamp_to_edge ) flags|=gxCanvas::CANVAS_TEX_CLAMPV;
		}
		return flags;
	}

	static string decodedURI( const char *uri ){
		if( !uri ) return string();
		string value(uri);
		if( !value.empty() ) cgltf_decode_uri(&value[0]);
		return value;
	}

	static bool loadImageSource( const cgltf_image *image,const string &modelFile,TextureSource &source ){
		if( !image ) return false;
		source.flags=gxCanvas::CANVAS_TEX_RGB|gxCanvas::CANVAS_TEX_ALPHA|gxCanvas::CANVAS_TEX_MIPMAP|gxCanvas::CANVAS_TEX_BILINEAR;
		if( image->buffer_view ){
			const uint8_t *bytes=cgltf_buffer_view_data(image->buffer_view);
			if( !bytes || !image->buffer_view->size ) return false;
			if( !decodeImageBytes(bytes,image->buffer_view->size,imageFormatFromMime(image->mime_type),source.width,source.height,source.pixels) ) return false;
			source.hasPixels=true;
			source.valid=true;
			return true;
		}
		if( !image->uri ) return false;
		string uri(image->uri);
		size_t comma=uri.find(',');
		if( uri.compare(0,5,"data:")==0 && comma!=string::npos ){
			vector<unsigned char> decoded;
			if( uri.find(";base64,",0)!=string::npos ){
				if( !decodeBase64(uri.substr(uri.find(";base64,",0)+8),decoded) ) return false;
			}else{
				return false;
			}
			if( !decodeImageBytes(&decoded[0],decoded.size(),imageFormatFromMime(image->mime_type),source.width,source.height,source.pixels) ) return false;
			source.hasPixels=true;
			source.valid=true;
			return true;
		}
		uri=decodedURI(uri.c_str());
		string file=fullfilename(filenamepath(modelFile)+uri);
		DWORD attributes=GetFileAttributesA(file.c_str());
		if( attributes==INVALID_FILE_ATTRIBUTES || (attributes&FILE_ATTRIBUTE_DIRECTORY) ) return false;
		source.file=file;
		source.valid=true;
		return true;
	}

	static Texture makeTexture( const TextureSource &source,const cgltf_texture_view &view ){
		Texture result;
		if( !source.valid ) return result;
		if( source.hasPixels ) result=Texture(source.width,source.height,source.flags,&source.pixels[0]);
		else{
			// External image paths must be resolved from the model's directory, including
			// nested relative directories, instead of the legacy basename-only cache path.
			CachedTexture::setPath("");
			result=Texture(source.file,source.flags);
		}
		int texcoord=view.texcoord;
		if( view.has_transform && view.transform.has_texcoord ) texcoord=view.transform.texcoord;
		if( texcoord==1 ) result.setFlags(gxScene::TEX_COORDS2);
		if( view.has_transform ){
			result.setScale(view.transform.scale[0],view.transform.scale[1]);
			result.setRotation(view.transform.rotation);
			result.setPosition(view.transform.offset[0],view.transform.offset[1]);
		}
		return result;
	}

	static void setMaterialTexture( Brush &brush,const cgltf_data *data,const vector<TextureSource> &sources,
		const cgltf_texture_view &view,int layer ){
		if( !view.texture ) return;
		cgltf_size textureIndex=cgltf_texture_index(data,view.texture);
		if( textureIndex>=data->textures_count || textureIndex>=sources.size() ) return;
		Texture texture=makeTexture(sources[textureIndex],view);
		brush.setTexture(layer,texture,0);
	}

	static void setMaterialDirect12Map( Brush &brush,const cgltf_data *data,const vector<TextureSource> &sources,
		const cgltf_texture_view &view,int mapType,int channel=0 ){
		if( !view.texture ) return;
		cgltf_size textureIndex=cgltf_texture_index(data,view.texture);
		if( textureIndex>=data->textures_count || textureIndex>=sources.size() ) return;
		Texture texture=makeTexture(sources[textureIndex],view);
		brush.setDirect12Map(mapType,texture,0,1.0f,channel);
	}

	static vector<Brush> buildMaterials( const cgltf_data *data,const vector<TextureSource> &sources ){
		vector<Brush> materials(data->materials_count);
		for( size_t i=0;i<data->materials_count;++i ){
			const cgltf_material &material=data->materials[i];
			Brush &brush=materials[i];
			const float *color=material.pbr_metallic_roughness.base_color_factor;
			brush.setColor(Vector(color[0],color[1],color[2]));
			brush.setAlpha(color[3]);
			brush.setRoughness(material.pbr_metallic_roughness.roughness_factor);
			brush.setMetallic(material.pbr_metallic_roughness.metallic_factor);
			brush.setShininess(1.0f-material.pbr_metallic_roughness.roughness_factor);
			brush.setDirect12PBR(material.has_pbr_metallic_roughness!=0);
			int fx=0;
			if( material.double_sided ) fx|=gxScene::FX_DOUBLESIDED;
			if( material.unlit ) fx|=gxScene::FX_FULLBRIGHT;
			if( material.alpha_mode==cgltf_alpha_mode_mask ) fx|=gxScene::FX_ALPHATEST;
			brush.setFX(fx);
			if( material.alpha_mode==cgltf_alpha_mode_blend ) brush.setBlend(gxScene::BLEND_ALPHA);
			if( material.has_pbr_metallic_roughness ){
				setMaterialDirect12Map(brush,data,sources,material.pbr_metallic_roughness.base_color_texture,1);
				// glTF packs roughness into G and metallic into B. The current
				// Direct12Map surface exposes roughness but keeps metallic scalar-only.
				setMaterialDirect12Map(brush,data,sources,material.pbr_metallic_roughness.metallic_roughness_texture,3,1);
			}
			setMaterialDirect12Map(brush,data,sources,material.normal_texture,2);
			setMaterialDirect12Map(brush,data,sources,material.occlusion_texture,4);
			setMaterialTexture(brush,data,sources,material.emissive_texture,4);
		}
		return materials;
	}

	static const cgltf_accessor *findAttribute( const cgltf_primitive *primitive,cgltf_attribute_type type,int index ){
		return cgltf_find_accessor(primitive,type,index);
	}

	static unsigned boneIndexFor( const cgltf_data *data,const cgltf_skin *skin,unsigned localIndex,
		const map<const cgltf_node*,unsigned> &boneIndices ){
		if( !skin || localIndex>=skin->joints_count ) return 255;
		map<const cgltf_node*,unsigned>::const_iterator it=boneIndices.find(skin->joints[localIndex]);
		return it==boneIndices.end() ? 255 : it->second;
	}

	static bool addVertex( const cgltf_primitive *primitive,size_t sourceIndex,const cgltf_skin *skin,
		const cgltf_data *data,const Transform &conversion,const map<const cgltf_node*,unsigned> &boneIndices ){
		const cgltf_accessor *position=findAttribute(primitive,cgltf_attribute_type_position,0);
		if( !position || sourceIndex>=position->count ) return false;
		Surface::Vertex vertex;
		float values[4]={0,0,0,1};
		if( !readFloatValues(position,sourceIndex,values,3) ) return false;
		vertex.coords=conversion*Vector(values[0],values[1],values[2]);

		const cgltf_accessor *normal=findAttribute(primitive,cgltf_attribute_type_normal,0);
		if( normal && readFloatValues(normal,sourceIndex,values,3) ){
			Matrix normalMatrix=~(-conversion.m);
			vertex.normal=normalMatrix*Vector(values[0],values[1],values[2]);
			vertex.normal.normalize();
		}

		const cgltf_accessor *uv0=findAttribute(primitive,cgltf_attribute_type_texcoord,0);
		if( uv0 && readFloatValues(uv0,sourceIndex,values,2) ){
			vertex.tex_coords[0][0]=values[0];
			vertex.tex_coords[0][1]=values[1];
		}
		const cgltf_accessor *uv1=findAttribute(primitive,cgltf_attribute_type_texcoord,1);
		if( uv1 && readFloatValues(uv1,sourceIndex,values,2) ){
			vertex.tex_coords[1][0]=values[0];
			vertex.tex_coords[1][1]=values[1];
		}

		const cgltf_accessor *color=findAttribute(primitive,cgltf_attribute_type_color,0);
		if( color ){
			float rgba[4]={1,1,1,1};
			size_t count=cgltf_num_components(color->type);
			if( (count==3 || count==4) && readFloatValues(color,sourceIndex,rgba,count) ) vertex.color=packColor(rgba);
		}

		const int destinationIndex=MeshLoader::numVertices();
		MeshLoader::addVertex(vertex);
		if( !skin ) return true;

		for( int set=0;set<2;++set ){
			const cgltf_accessor *joints=findAttribute(primitive,cgltf_attribute_type_joints,set);
			const cgltf_accessor *weights=findAttribute(primitive,cgltf_attribute_type_weights,set);
			if( !joints || !weights ) continue;
			unsigned jointValues[4]={0,0,0,0};
			float weightValues[4]={0,0,0,0};
			if( !readUIntValues(joints,sourceIndex,jointValues,4) || !readFloatValues(weights,sourceIndex,weightValues,4) ) continue;
			for( int i=0;i<4;++i ){
				unsigned bone=boneIndexFor(data,skin,jointValues[i],boneIndices);
				if( bone<255 && weightValues[i]>0.0f ) MeshLoader::addBone(destinationIndex,weightValues[i],(int)bone);
			}
		}
		return true;
	}

	struct PrimitiveBuild{
		Entity *node;
		const cgltf_primitive *primitive;
		const cgltf_skin *skin;
		const cgltf_data *data;
		const Transform *conversion;
		const map<const cgltf_node*,unsigned> *boneIndices;
		const vector<Brush> *materials;
		vector<pair<MeshModel*,const cgltf_skin*> > *skinnedChunks;
		map<size_t,int> vertexMap;
		MeshModel *chunk;
		int triangleCount;
		size_t chunkIndex;
		bool hasNormals,skinned;
		string name;

		PrimitiveBuild( Entity *node,const cgltf_primitive *primitive,const cgltf_skin *skin,
			const cgltf_data *data,const Transform *conversion,const map<const cgltf_node*,unsigned> *boneIndices,
			const vector<Brush> *materials,vector<pair<MeshModel*,const cgltf_skin*> > *skinnedChunks,const string &name ):
			node(node),primitive(primitive),skin(skin),data(data),conversion(conversion),boneIndices(boneIndices),materials(materials),
			skinnedChunks(skinnedChunks),chunk(0),triangleCount(0),chunkIndex(0),
			hasNormals(findAttribute(primitive,cgltf_attribute_type_normal,0)!=0),
			skinned(skin && findAttribute(primitive,cgltf_attribute_type_joints,0) && findAttribute(primitive,cgltf_attribute_type_weights,0)),name(name){
		}

		void beginChunk(){
			MeshLoader::beginMesh();
			chunk=d_new MeshModel();
			triangleCount=0;
			vertexMap.clear();
		}

		void finishChunk(){
			if( !chunk ) return;
			MeshModel *finished=chunk;
			chunk=0;
			if( !triangleCount ){
				MeshLoader::endMesh(0);
				delete finished;
				return;
			}
			MeshLoader::endMesh(finished);
			if( !hasNormals ) finished->updateNormals();
			finished->setName(name+".part."+numberString(chunkIndex++));
			finished->setParent(node);
			if( skinned && skinnedChunks ) skinnedChunks->push_back(make_pair(finished,skin));
			vertexMap.clear();
		}

		bool mapVertex(size_t sourceIndex,int &localIndex){
			map<size_t,int>::const_iterator found=vertexMap.find(sourceIndex);
			if( found!=vertexMap.end() ){
				localIndex=found->second;
				return true;
			}
			const cgltf_accessor *position=findAttribute(primitive,cgltf_attribute_type_position,0);
			if( !position || sourceIndex>=position->count ) return false;
			localIndex=MeshLoader::numVertices();
			if( !addVertex(primitive,sourceIndex,skin,data,*conversion,*boneIndices) ) return false;
			vertexMap[sourceIndex]=localIndex;
			return true;
		}

		bool addTriangle(size_t a,size_t b,size_t c,const Brush &brush){
			const cgltf_accessor *position=findAttribute(primitive,cgltf_attribute_type_position,0);
			if( !position || a>=position->count || b>=position->count || c>=position->count ) return false;
			if( !chunk ) beginChunk();
			int missing=0;
			if( vertexMap.find(a)==vertexMap.end() ) ++missing;
			if( b!=a && vertexMap.find(b)==vertexMap.end() ) ++missing;
			if( c!=a && c!=b && vertexMap.find(c)==vertexMap.end() ) ++missing;
			if( vertexMap.size()+missing>GLB_MAX_SURFACE_VERTICES ){
				finishChunk();
				beginChunk();
			}
			int va,vb,vc;
			if( !mapVertex(a,va) || !mapVertex(b,vb) || !mapVertex(c,vc) ) return false;
			MeshLoader::addTriangle(va,vb,vc,brush);
			++triangleCount;
			return true;
		}
	};

	static size_t indexAt( const cgltf_primitive *primitive,const cgltf_accessor *position,size_t index ){
		return primitive->indices ? cgltf_accessor_read_index(primitive->indices,index) : index;
	}

	static void importPrimitive( Entity *node,const cgltf_primitive *primitive,const cgltf_skin *skin,
		const cgltf_data *data,const Transform &conversion,const map<const cgltf_node*,unsigned> &boneIndices,
		const vector<Brush> &materials,vector<pair<MeshModel*,const cgltf_skin*> > &skinnedChunks,
		bool flipWinding,const string &name ){
		if( !primitive || primitive->type==cgltf_primitive_type_points ||
			primitive->type==cgltf_primitive_type_lines || primitive->type==cgltf_primitive_type_line_loop ||
			primitive->type==cgltf_primitive_type_line_strip ) return;
		if( primitive->has_draco_mesh_compression ){
			reportGLBError(name,"Draco-compressed geometry needs a Draco decoder and was skipped");
			return;
		}
		const cgltf_accessor *position=findAttribute(primitive,cgltf_attribute_type_position,0);
		if( !position || !position->count ) return;
		const size_t indexCount=primitive->indices ? primitive->indices->count : position->count;
		size_t triangleCount=0;
		if( primitive->type==cgltf_primitive_type_triangles ) triangleCount=indexCount/3;
		else if( primitive->type==cgltf_primitive_type_triangle_strip || primitive->type==cgltf_primitive_type_triangle_fan )
			triangleCount=indexCount>=3 ? indexCount-2 : 0;
		if( !triangleCount ) return;

		Brush brush;
		if( primitive->material ){
			cgltf_size materialIndex=cgltf_material_index(data,primitive->material);
			if( materialIndex<materials.size() ) brush=materials[materialIndex];
		}
		PrimitiveBuild builder(node,primitive,skin,data,&conversion,&boneIndices,&materials,&skinnedChunks,name);
		bool valid=true;
		for( size_t i=0;i<triangleCount;++i ){
			size_t a,b,c;
			if( primitive->type==cgltf_primitive_type_triangles ){
				a=indexAt(primitive,position,i*3);
				b=indexAt(primitive,position,i*3+1);
				c=indexAt(primitive,position,i*3+2);
			}else if( primitive->type==cgltf_primitive_type_triangle_strip ){
				a=indexAt(primitive,position,i);
				b=indexAt(primitive,position,i+1);
				c=indexAt(primitive,position,i+2);
				if( i&1 ) std::swap(a,b);
			}else{
			a=indexAt(primitive,position,0);
			b=indexAt(primitive,position,i+1);
			c=indexAt(primitive,position,i+2);
			}
			if( flipWinding ) std::swap(b,c);
			if( a>=position->count || b>=position->count || c>=position->count ||
				!builder.addTriangle(a,b,c,brush) ){
				valid=false;
				break;
			}
		}
		if( !valid ) reportGLBError(name,"Invalid index or vertex attribute; remaining primitive data was skipped");
		builder.finishChunk();
	}

	static bool decodeAccessorVec( const cgltf_accessor *accessor,size_t index,float *values,size_t count ){
		return readFloatValues(accessor,index,values,count);
	}

	static int animationFrame( float seconds ){
		if( seconds<=0 ) return 0;
		const double frame=(double)seconds*GLB_ANIMATION_FPS;
		if( frame>1000000.0 ) return 1000000;
		return (int)(frame+0.5);
	}

	static float animationDuration( const cgltf_animation *animation ){
		float duration=0;
		if( !animation ) return duration;
		for( size_t i=0;i<animation->samplers_count;++i ){
			const cgltf_accessor *input=animation->samplers[i].input;
			if( input && input->has_max && input->max[0]>duration ) duration=input->max[0];
			else if( input && input->count ){
				float value=0;
				if( cgltf_accessor_read_float(input,input->count-1,&value,1) && value>duration ) duration=value;
			}
		}
		return duration;
	}

	static Vector convertAnimationScale( const Transform &conversion,const Vector &scale ){
		Transform scaleTransform(Matrix(Vector(scale.x,0,0),Vector(0,scale.y,0),Vector(0,0,scale.z)));
		Transform converted=convertTransform(conversion,scaleTransform);
		return Vector(converted.m.i.x,converted.m.j.y,converted.m.k.z);
	}

	static Quat convertAnimationRotation( const Transform &conversion,const float *xyzw ){
		Quat rotation(xyzw[3],Vector(xyzw[0],xyzw[1],xyzw[2]));
		rotation.normalize();
		Transform converted=convertTransform(conversion,Transform(Matrix(rotation)));
		return matrixQuat(converted.m).normalized();
	}

	static Vector cubicSample3( const cgltf_accessor *output,size_t previous,size_t next,float amount,float duration ){
		float p0[3],m0[3],p1[3],m1[3];
		if( !decodeAccessorVec(output,previous*3+1,p0,3) || !decodeAccessorVec(output,previous*3+2,m0,3) ||
			!decodeAccessorVec(output,next*3+1,p1,3) || !decodeAccessorVec(output,next*3,m1,3) ) return Vector();
		float t2=amount*amount,t3=t2*amount;
		float h00=2*t3-3*t2+1,h10=t3-2*t2+amount,h01=-2*t3+3*t2,h11=t3-t2;
		return Vector(
			h00*p0[0]+h10*duration*m0[0]+h01*p1[0]+h11*duration*m1[0],
			h00*p0[1]+h10*duration*m0[1]+h01*p1[1]+h11*duration*m1[1],
			h00*p0[2]+h10*duration*m0[2]+h01*p1[2]+h11*duration*m1[2]
		);
	}

	static Quat cubicSample4( const cgltf_accessor *output,size_t previous,size_t next,float amount,float duration ){
		float p0[4],m0[4],p1[4],m1[4];
		if( !decodeAccessorVec(output,previous*3+1,p0,4) || !decodeAccessorVec(output,previous*3+2,m0,4) ||
			!decodeAccessorVec(output,next*3+1,p1,4) || !decodeAccessorVec(output,next*3,m1,4) ) return Quat();
		float t2=amount*amount,t3=t2*amount;
		float h00=2*t3-3*t2+1,h10=t3-2*t2+amount,h01=-2*t3+3*t2,h11=t3-t2;
		Quat value(
			h00*p0[3]+h10*duration*m0[3]+h01*p1[3]+h11*duration*m1[3],
			Vector(
				h00*p0[0]+h10*duration*m0[0]+h01*p1[0]+h11*duration*m1[0],
				h00*p0[1]+h10*duration*m0[1]+h01*p1[1]+h11*duration*m1[1],
				h00*p0[2]+h10*duration*m0[2]+h01*p1[2]+h11*duration*m1[2]
			)
		);
		value.normalize();
		return value;
	}

	static size_t animationSegment( const cgltf_accessor *input,float time ){
		if( !input || input->count<2 ) return 0;
		float value=0;
		for( size_t i=0;i+1<input->count;++i ){
			if( !cgltf_accessor_read_float(input,i+1,&value,1) || time<=value ) return i;
		}
		return input->count-2;
	}

	static void importAnimationChannel( const cgltf_animation_channel *channel,const cgltf_data *data,
		const Transform &conversion,vector<Animation> &keys,const map<const cgltf_node*,unsigned> &animationIndices,
		int &durationFrames ){
		if( !channel || !channel->target_node || !channel->sampler || !channel->sampler->input || !channel->sampler->output ) return;
		map<const cgltf_node*,unsigned>::const_iterator index=animationIndices.find(channel->target_node);
		if( index==animationIndices.end() || index->second>=keys.size() ) return;
		const cgltf_accessor *input=channel->sampler->input;
		const cgltf_accessor *output=channel->sampler->output;
		if( !input->count ) return;
		float lastTime=0;
		if( !cgltf_accessor_read_float(input,input->count-1,&lastTime,1) ) return;
		int channelDuration=animationFrame(lastTime);
		if( channelDuration>durationFrames ) durationFrames=channelDuration;
		Animation &animation=keys[index->second];
		bool step=channel->sampler->interpolation==cgltf_interpolation_type_step;
		bool cubic=channel->sampler->interpolation==cgltf_interpolation_type_cubic_spline;
		if( cubic ){
			if( input->count==1 ){
				if( channel->target_path==cgltf_animation_path_type_translation || channel->target_path==cgltf_animation_path_type_scale ){
					float value[3];
					if( readFloatValues(output,1,value,3) ){
						Vector v(value[0],value[1],value[2]);
						if( channel->target_path==cgltf_animation_path_type_translation ) animation.setPositionKey(0,conversion.m*v);
						else animation.setScaleKey(0,convertAnimationScale(conversion,v));
					}
				}else if( channel->target_path==cgltf_animation_path_type_rotation ){
					float value[4];
					if( readFloatValues(output,1,value,4) ) animation.setRotationKey(0,convertAnimationRotation(conversion,value));
				}
				return;
			}
			const int end=channelDuration;
			const int sampleStride=end>30000 ? (end+29999)/30000 : 1;
			for( int frame=0;frame<=end;frame+=sampleStride ){
				float time=(float)frame/GLB_ANIMATION_FPS;
				size_t seg=animationSegment(input,time);
				float t0=0,t1=0;
				cgltf_accessor_read_float(input,seg,&t0,1);
				if( input->count>1 ) cgltf_accessor_read_float(input,seg+1,&t1,1);
				float amount=t1>t0 ? max(0.0f,min(1.0f,(time-t0)/(t1-t0))) : 0.0f;
				if( channel->target_path==cgltf_animation_path_type_translation || channel->target_path==cgltf_animation_path_type_scale ){
					Vector value=cubicSample3(output,seg,seg+1,amount,t1-t0);
					if( channel->target_path==cgltf_animation_path_type_translation ) animation.setPositionKey(frame,conversion.m*value);
					else animation.setScaleKey(frame,convertAnimationScale(conversion,value));
				}else if( channel->target_path==cgltf_animation_path_type_rotation ){
					Quat value=cubicSample4(output,seg,seg+1,amount,t1-t0);
					float xyzw[4]={value.v.x,value.v.y,value.v.z,value.w};
					animation.setRotationKey(frame,convertAnimationRotation(conversion,xyzw));
				}
			}
			if( end%sampleStride ){
				const int frame=end;
				float time=(float)frame/GLB_ANIMATION_FPS;
				size_t seg=animationSegment(input,time);
				float t0=0,t1=0;
				cgltf_accessor_read_float(input,seg,&t0,1);
				if( input->count>1 ) cgltf_accessor_read_float(input,seg+1,&t1,1);
				float amount=t1>t0 ? max(0.0f,min(1.0f,(time-t0)/(t1-t0))) : 0.0f;
				if( channel->target_path==cgltf_animation_path_type_translation || channel->target_path==cgltf_animation_path_type_scale ){
					Vector value=cubicSample3(output,seg,seg+1,amount,t1-t0);
					if( channel->target_path==cgltf_animation_path_type_translation ) animation.setPositionKey(frame,conversion.m*value);
					else animation.setScaleKey(frame,convertAnimationScale(conversion,value));
				}else if( channel->target_path==cgltf_animation_path_type_rotation ){
					Quat value=cubicSample4(output,seg,seg+1,amount,t1-t0);
					float xyzw[4]={value.v.x,value.v.y,value.v.z,value.w};
					animation.setRotationKey(frame,convertAnimationRotation(conversion,xyzw));
				}
			}
			return;
		}
		for( size_t i=0;i<input->count;++i ){
			float time=0;
			if( !cgltf_accessor_read_float(input,i,&time,1) ) continue;
			int frame=animationFrame(time);
			if( channel->target_path==cgltf_animation_path_type_translation || channel->target_path==cgltf_animation_path_type_scale ){
				float value[3];
				if( !readFloatValues(output,i,value,3) ) continue;
				Vector v(value[0],value[1],value[2]);
				if( channel->target_path==cgltf_animation_path_type_translation ) animation.setPositionKey(frame,conversion.m*v,step);
				else animation.setScaleKey(frame,convertAnimationScale(conversion,v),step);
			}else if( channel->target_path==cgltf_animation_path_type_rotation ){
				float value[4];
				if( !readFloatValues(output,i,value,4) ) continue;
				animation.setRotationKey(frame,convertAnimationRotation(conversion,value),step);
			}
		}
		(void)data;
	}

	static void gatherObjects( Entity *entity,vector<Object*> &objects ){
		if( Object *object=entity->getObject() ) objects.push_back(object);
		for( Entity *child=entity->children();child;child=child->successor() ) gatherObjects(child,objects);
	}
}

MeshModel *GLBLoader::load( const string &file,const Transform &conversion,int hint ){
	cgltf_data *data=0;
	cgltf_options options;
	memset(&options,0,sizeof(options));
	cgltf_result result=cgltf_parse_file(&options,file.c_str(),&data);
	if( result!=cgltf_result_success || !data ){
		reportGLBError(file,"could not parse glTF/GLB container");
		if( data ) cgltf_free(data);
		return 0;
	}
	if( cgltf_load_buffers(&options,data,file.c_str())!=cgltf_result_success || cgltf_validate(data)!=cgltf_result_success ){
		reportGLBError(file,"buffer loading or glTF validation failed");
		cgltf_free(data);
		return 0;
	}

	const bool animationOnly=(hint&HINT_ANIMONLY)!=0;
	MeshModel *root=d_new MeshModel();
	root->setName("GLBRoot");

	vector<Object*> nodeObjects(data->nodes_count,0);
	vector<string> names(data->nodes_count);
	map<string,int> nameCounts;
	for( size_t i=0;i<data->nodes_count;++i ){
		const cgltf_node &node=data->nodes[i];
		string name=node.name && node.name[0] ? node.name : "node_"+numberString(i);
		++nameCounts[name];
	}
	for( size_t i=0;i<data->nodes_count;++i ){
		const cgltf_node &node=data->nodes[i];
		Pivot *object=d_new Pivot();
		names[i]=nodeName(&node,i,nameCounts);
		object->setName(names[i]);
		cgltf_float matrix[16];
		cgltf_node_transform_local(&node,matrix);
		object->setLocalTform(convertTransform(conversion,fromGLTFMatrix(matrix)));
		nodeObjects[i]=object;
	}

	vector<TextureSource> textureSources(data->textures_count);
	for( size_t i=0;i<data->textures_count;++i ){
		const cgltf_texture &texture=data->textures[i];
		if( !texture.image ) continue;
		cgltf_size imageIndex=cgltf_image_index(data,texture.image);
		if( imageIndex>=data->images_count ) continue;
		if( loadImageSource(&data->images[imageIndex],file,textureSources[i]) ){
			textureSources[i].flags=textureFlags(texture.sampler);
		}else reportGLBError(file,"an image could not be decoded; its material will be untextured");
	}
	vector<Brush> materials=buildMaterials(data,textureSources);

	map<const cgltf_node*,unsigned> boneIndices;
	set<const cgltf_node*> jointNodes;
	for( size_t i=0;i<data->skins_count;++i ){
		for( size_t j=0;j<data->skins[i].joints_count;++j ) jointNodes.insert(data->skins[i].joints[j]);
	}
	if( jointNodes.size()>254 ){
		reportGLBError(file,"more than 254 distinct skin joints exceed the BlitzDX vertex bone index limit");
		cgltf_free(data);
		delete root;
		return 0;
	}
	vector<Object*> animatorObjects;
	animatorObjects.push_back(root);
	for( size_t i=0;i<data->nodes_count;++i ){
		if( !jointNodes.count(&data->nodes[i]) ) continue;
		unsigned index=(unsigned)animatorObjects.size();
		boneIndices[&data->nodes[i]]=index;
		animatorObjects.push_back(nodeObjects[i]);
	}

	// Build the glTF hierarchy before adding mesh primitive chunks.
	for( size_t i=0;i<data->nodes_count;++i ){
		if( !data->nodes[i].parent ) continue;
		cgltf_size parentIndex=cgltf_node_index(data,data->nodes[i].parent);
		if( parentIndex<data->nodes_count ) nodeObjects[i]->setParent(nodeObjects[parentIndex]);
	}
	set<const cgltf_node*> activeRoots;
	if( data->scene ){
		for( size_t i=0;i<data->scene->nodes_count;++i ) activeRoots.insert(data->scene->nodes[i]);
	}
	for( size_t i=0;i<data->nodes_count;++i ){
		if( data->nodes[i].parent ) continue;
		nodeObjects[i]->setParent(root);
		if( data->scene && !activeRoots.count(&data->nodes[i]) ) nodeObjects[i]->setVisible(false);
	}

	vector<pair<MeshModel*,const cgltf_skin*> > skinnedChunks;
	const bool flipWinding=conversion.m.determinant()<0.0f;
	if( !animationOnly ){
		for( size_t i=0;i<data->nodes_count;++i ){
			const cgltf_node &node=data->nodes[i];
			if( !node.mesh ) continue;
			cgltf_size meshIndex=cgltf_mesh_index(data,node.mesh);
			for( size_t p=0;p<node.mesh->primitives_count;++p ){
				string meshName=names[i]+".mesh."+numberString(meshIndex)+".primitive."+numberString(p);
				importPrimitive(nodeObjects[i],&node.mesh->primitives[p],node.skin,data,
					conversion,boneIndices,materials,skinnedChunks,flipWinding,meshName);
			}
		}
	}

	// Collect primitive meshes after import. importPrimitive creates each chunk under
	// its node pivot; enumerate the completed tree so the animator and skinned surfaces
	// share the exact same bone index table.
	vector<Object*> treeObjects;
	gatherObjects(root,treeObjects);
	for( size_t i=0;i<treeObjects.size();++i ){
		if( std::find(animatorObjects.begin(),animatorObjects.end(),treeObjects[i])==animatorObjects.end() )
			animatorObjects.push_back(treeObjects[i]);
	}
	map<const cgltf_node*,unsigned> animationIndices;
	for( size_t i=0;i<data->nodes_count;++i ){
		for( size_t j=0;j<animatorObjects.size();++j ){
			if( animatorObjects[j]==nodeObjects[i] ){
				animationIndices[&data->nodes[i]]=(unsigned)j;
				break;
			}
		}
	}

	vector<Animation> animationKeys;
	int animationFrames=1;
	Animator *animator=0;
	if( data->animations_count ){
		for( size_t a=0;a<data->animations_count;++a ){
			const cgltf_animation &gltfAnimation=data->animations[a];
			vector<Animation> keys(animatorObjects.size());
			int duration=animationFrame(animationDuration(&gltfAnimation));
			for( size_t c=0;c<gltfAnimation.channels_count;++c )
				importAnimationChannel(&gltfAnimation.channels[c],data,conversion,keys,animationIndices,duration);
			if( duration>animationFrames ) animationFrames=duration;
			for( size_t k=0;k<animatorObjects.size();++k ) animatorObjects[k]->setAnimation(keys[k]);
			if( !animator ) animator=d_new Animator(animatorObjects,max(1,duration));
			else animator->addSeq(max(1,duration));
		}
	}
	if( !animator && !jointNodes.empty() ) animator=d_new Animator(animatorObjects,1);
	if( animator ) root->setAnimator(animator);

	// Attach the shared animator and each skin's inverse-bind matrices after the
	// animator object ordering is final.
	if( animator ){
		for( size_t i=0;i<skinnedChunks.size();++i ){
			MeshModel *mesh=skinnedChunks[i].first;
			const cgltf_skin *skin=skinnedChunks[i].second;
			vector<Transform> inverseBinds(animatorObjects.size());
			for( size_t j=0;j<skin->joints_count;++j ){
				map<const cgltf_node*,unsigned>::const_iterator bone=boneIndices.find(skin->joints[j]);
				if( bone==boneIndices.end() || bone->second>=inverseBinds.size() ) continue;
				if( skin->inverse_bind_matrices ){
					cgltf_float m[16];
					if( cgltf_accessor_read_float(skin->inverse_bind_matrices,j,m,16) )
						inverseBinds[bone->second]=convertTransform(conversion,fromGLTFMatrix(m));
				}
			}
			mesh->setSkeletonAnimator(animator);
			mesh->createBones(inverseBinds);
		}
	}

	cgltf_free(data);
	return root;
}
