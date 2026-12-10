// Native x64 X-File loader using the D3DX9 X-File interfaces.
// The Win32 implementation remains in loader_x.cpp and continues to use
// the original DirectXFile API.

extern gxRuntime *gx_runtime;

static map<string,MeshModel*> frames_map;
static int anim_len;

static bool conv,flip_tris;
static Transform conv_tform;
static bool collapse,animonly;

class XFileDataPtr {
public:
    explicit XFileDataPtr(ID3DXFileData *value=0):ptr(value){}
    XFileDataPtr(const XFileDataPtr &other):ptr(other.ptr){ if(ptr) ptr->AddRef(); }
    XFileDataPtr& operator=(const XFileDataPtr &other){
        if(this!=&other){
            if(ptr) ptr->Release();
            ptr=other.ptr;
            if(ptr) ptr->AddRef();
        }
        return *this;
    }
    ~XFileDataPtr(){ if(ptr) ptr->Release(); }
    ID3DXFileData *get() const { return ptr; }
    ID3DXFileData *operator->() const { return ptr; }
    operator bool() const { return ptr!=0; }
private:
    ID3DXFileData *ptr;
};

// D3DX9's X-File Lock buffer is not guaranteed to be naturally aligned.
// Copy it while locked into vector storage before reading numeric fields.
class XFileDataBuffer {
public:
    explicit XFileDataBuffer(ID3DXFileData *source):fileData(source),locked(false),byteCount(0){}
    ~XFileDataBuffer(){ if(locked && fileData) fileData->Unlock(); }

    bool open(){
        if(!fileData) return false;
        SIZE_T size=0;
        const void *source=0;
        if(FAILED(fileData->Lock(&size,&source))) return false;
        locked=true;
        byteCount=(size_t)size;
        if(byteCount && !source) return false;
        bytes.resize(byteCount);
        if(byteCount) memcpy(&bytes[0],source,byteCount);
        return true;
    }

    const BYTE *data() const { return bytes.empty()?0:&bytes[0]; }
    size_t size() const { return byteCount; }
    size_t words() const { return byteCount/sizeof(int); }

private:
    XFileDataBuffer(const XFileDataBuffer&);
    XFileDataBuffer& operator=(const XFileDataBuffer&);
    ID3DXFileData *fileData;
    bool locked;
    size_t byteCount;
    vector<BYTE> bytes;
};

static ID3DXFileData *resolveXFileObject(ID3DXFileEnumObject *enumerator,ID3DXFileData *object){
    if(!enumerator || !object) return 0;

    // Non-reference objects are returned with a new reference so callers can
    // manage every returned child with the same release rules.
    if(!object->IsReference()){
        object->AddRef();
        return object;
    }

    ID3DXFileData *resolved=0;
    GUID id=GUID_NULL;
    if(SUCCEEDED(object->GetId(&id)) && !IsEqualGUID(id,GUID_NULL))
        enumerator->GetDataObjectById(id,&resolved);

    // Some text .X files use named references without an explicit object ID.
    if(!resolved){
        SIZE_T nameLength=0;
        if(SUCCEEDED(object->GetName(0,&nameLength)) && nameLength){
            vector<char> name((size_t)nameLength+1,0);
            SIZE_T capacity=(SIZE_T)name.size();
            if(SUCCEEDED(object->GetName(&name[0],&capacity)) && name[0])
                enumerator->GetDataObjectByName(&name[0],&resolved);
        }
    }
    return resolved;
}

static XFileDataPtr getResolvedChild(ID3DXFileEnumObject *enumerator,ID3DXFileData *parent,SIZE_T index,bool resolveReferences=true){
    ID3DXFileData *child=0;
    if(!parent || FAILED(parent->GetChild(index,&child)) || !child) return XFileDataPtr();

    ID3DXFileData *result=0;
    if(!resolveReferences && child->IsReference()){
        child->Release();
        return XFileDataPtr();
    }
    result=resolveXFileObject(enumerator,child);
    child->Release();
    return XFileDataPtr(result);
}

static SIZE_T getChildCount(ID3DXFileData *data){
    SIZE_T count=0;
    if(!data || FAILED(data->GetChildren(&count))) return 0;
    return count;
}

static bool getXFileType(ID3DXFileData *data,GUID &type){
    return data && SUCCEEDED(data->GetType(&type));
}

static string getXFileName(ID3DXFileData *data){
    SIZE_T length=0;
    if(!data || FAILED(data->GetName(0,&length)) || !length) return "";
    vector<char> name((size_t)length+1,0);
    SIZE_T capacity=(SIZE_T)name.size();
    if(FAILED(data->GetName(&name[0],&capacity))) return "";
    return string(&name[0]);
}

static void parseAnimKey(ID3DXFileData *fileData,MeshModel *entity){
    XFileDataBuffer buffer(fileData);
    if(!buffer.open() || buffer.words()<2) return;

    const int *data=(const int*)buffer.data();
    size_t remaining=buffer.words();
    int type=*data++;--remaining;
    int count=*data++;--remaining;
    if(count<0 || (size_t)count>remaining/2) return;

    Animation anim=entity->getAnimation();
    for(int k=0;k<count;++k){
        if(remaining<2) break;
        int time=data[0];
        int valueCount=data[1];
        data+=2;remaining-=2;
        if(valueCount<0 || (size_t)valueCount>remaining) break;
        if(time>anim_len) anim_len=time;

        switch(type){
        case 0:
            if(valueCount==4){
                Quat rot;
                memcpy(&rot,data,sizeof(Quat));
                if(conv){
                    if(fabs(rot.w)<1-EPSILON){
                        rot.normalize();
                        float half=acosf(rot.w);
                        if(flip_tris) half=-half;
                        rot=Quat(cosf(half),(conv_tform.m*rot.v).normalized()*sinf(half));
                    }else rot=Quat();
                }
                anim.setRotationKey(time,rot);
            }
            break;
        case 1:
            if(valueCount==3){
                Vector scale;
                memcpy(&scale,data,sizeof(Vector));
                if(conv) scale=conv_tform.m*scale;
                scale.x=fabs(scale.x);scale.y=fabs(scale.y);scale.z=fabs(scale.z);
                anim.setScaleKey(time,scale);
            }
            break;
        case 2:
            if(valueCount==3){
                Vector position;
                memcpy(&position,data,sizeof(Vector));
                if(conv) position=conv_tform*position;
                anim.setPositionKey(time,position);
            }
            break;
        }
        data+=valueCount;
        remaining-=(size_t)valueCount;
    }
    entity->setAnimation(anim);
}

static void parseAnim(ID3DXFileEnumObject *enumerator,ID3DXFileData *fileData){
    MeshModel *frame=0;
    const SIZE_T childCount=getChildCount(fileData);

    // Resolve the frame reference first. In text and binary .X files the
    // reference is not required to precede every AnimationKey child.
    for(SIZE_T i=0;i<childCount;++i){
        ID3DXFileData *rawChild=0;
        if(FAILED(fileData->GetChild(i,&rawChild)) || !rawChild) continue;
        const bool isReference=rawChild->IsReference()!=FALSE;
        rawChild->Release();
        if(!isReference) continue;

        XFileDataPtr child=getResolvedChild(enumerator,fileData,i,true);
        if(!child) continue;
        GUID type;
        if(getXFileType(child.get(),type) && IsEqualGUID(type,TID_D3DRMFrame)){
            map<string,MeshModel*>::iterator it=frames_map.find(getXFileName(child.get()));
            if(it!=frames_map.end()) frame=it->second;
            if(frame) break;
        }
    }

    if(!frame) return;
    for(SIZE_T i=0;i<childCount;++i){
        XFileDataPtr child=getResolvedChild(enumerator,fileData,i,false);
        if(!child) continue;
        GUID type;
        if(getXFileType(child.get(),type) && IsEqualGUID(type,TID_D3DRMAnimationKey))
            parseAnimKey(child.get(),frame);
    }
}

static void parseAnimSet(ID3DXFileEnumObject *enumerator,ID3DXFileData *fileData){
    const SIZE_T count=getChildCount(fileData);
    for(SIZE_T i=0;i<count;++i){
        XFileDataPtr child=getResolvedChild(enumerator,fileData,i,true);
        if(!child) continue;
        GUID type;
        if(getXFileType(child.get(),type) && IsEqualGUID(type,TID_D3DRMAnimation))
            parseAnim(enumerator,child.get());
    }
}

static Brush parseMaterial(ID3DXFileEnumObject *enumerator,ID3DXFileData *fileData){
    Brush brush;
    XFileDataBuffer buffer(fileData);
    if(buffer.open() && buffer.size()>=sizeof(float)*4){
        const float *data=(const float*)buffer.data();
        brush.setColor(Vector(data[0],data[1],data[2]));
        if(data[3]) brush.setAlpha(data[3]);
    }

    const SIZE_T count=getChildCount(fileData);
    for(SIZE_T i=0;i<count;++i){
        XFileDataPtr child=getResolvedChild(enumerator,fileData,i,true);
        if(!child) continue;
        GUID type;
        if(!getXFileType(child.get(),type) || !IsEqualGUID(type,TID_D3DRMTextureFilename)) continue;

        XFileDataBuffer textureBuffer(child.get());
        if(textureBuffer.open() && textureBuffer.size()>=sizeof(char*)){ 
            // The D3DX9 X-File implementation stores STRING data as a pointer
            // in the locked template buffer (the same layout as the legacy API).
            char *textureName=*(char* const*)textureBuffer.data();
            if(textureName && textureName[0]){
                brush.setTexture(0,Texture(textureName,0),0);
                brush.setColor(Vector(1,1,1));
            }
        }
    }
    return brush;
}

struct FaceX {
    const int *data;
    int mat_index;
    explicit FaceX(const int *value):data(value),mat_index(0){}
};

static void parseMaterialList(ID3DXFileEnumObject *enumerator,ID3DXFileData *fileData,
                              vector<FaceX> &faces,vector<Brush> &materials){
    XFileDataBuffer buffer(fileData);
    if(buffer.open() && buffer.words()>=2){
        const int *data=(const int*)buffer.data();
        const int materialCount=data[0];
        const int faceCount=data[1];
        data+=2;
        size_t remaining=buffer.words()-2;
        if(materialCount>=0 && faceCount>=0 && (size_t)faceCount<=remaining){
            for(int k=0;k<faceCount && (size_t)k<faces.size();++k)
                faces[k].mat_index=data[k];
        }
    }

    const SIZE_T count=getChildCount(fileData);
    for(SIZE_T i=0;i<count;++i){
        XFileDataPtr child=getResolvedChild(enumerator,fileData,i,true);
        if(!child) continue;
        GUID type;
        if(getXFileType(child.get(),type) && IsEqualGUID(type,TID_D3DRMMaterial))
            materials.push_back(parseMaterial(enumerator,child.get()));
    }
}

static void parseMesh(ID3DXFileEnumObject *enumerator,ID3DXFileData *fileData,MeshModel *mesh){
    XFileDataBuffer meshBuffer(fileData);
    if(!meshBuffer.open() || meshBuffer.words()<2) return;

    const int *meshData=(const int*)meshBuffer.data();
    size_t remaining=meshBuffer.words();
    const int vertexCount=*meshData++;--remaining;
    if(vertexCount<0 || (size_t)vertexCount>remaining/3) return;
    const int *vertexData=meshData;
    meshData+=(size_t)vertexCount*3;
    remaining-=(size_t)vertexCount*3;
    if(!remaining) return;

    const int faceCount=*meshData++;--remaining;
    if(faceCount<0 || (size_t)faceCount>remaining) return;
    vector<FaceX> faces;
    faces.reserve((size_t)faceCount);
    for(int k=0;k<faceCount;++k){
        if(!remaining) return;
        const int count=*meshData;
        if(count<0 || (size_t)count+1>remaining) return;
        faces.push_back(FaceX(meshData));
        meshData+=(size_t)count+1;
        remaining-=(size_t)count+1;
    }

    vector<Brush> materials;
    bool normals=false;
    MeshLoader::beginMesh();

    for(int k=0;k<vertexCount;++k){
        Surface::Vertex vertex;
        memcpy(&vertex.coords,vertexData+(size_t)k*3,sizeof(Vector));
        if(conv) vertex.coords=conv_tform*vertex.coords;
        vertex.color=0xffffffff;
        MeshLoader::addVertex(vertex);
    }

    const SIZE_T childCount=getChildCount(fileData);
    for(SIZE_T i=0;i<childCount;++i){
        XFileDataPtr child=getResolvedChild(enumerator,fileData,i,true);
        if(!child) continue;
        GUID type;
        if(!getXFileType(child.get(),type)) continue;

        if(IsEqualGUID(type,TID_D3DRMMeshMaterialList)){
            parseMaterialList(enumerator,child.get(),faces,materials);
        }else if(IsEqualGUID(type,TID_D3DRMMeshTextureCoords)){
            XFileDataBuffer buffer(child.get());
            if(!buffer.open() || buffer.words()<1) continue;
            const int *data=(const int*)buffer.data();
            const int count=*data++;
            if(count==vertexCount && count>=0 && (size_t)count<=(buffer.words()-1)/2){
                const float *coords=(const float*)data;
                for(int k=0;k<count;++k){
                    Surface::Vertex &vertex=MeshLoader::refVertex(k);
                    const float u=coords[k*2];
                    const float v=coords[k*2+1];
                    vertex.tex_coords[0][0]=vertex.tex_coords[1][0]=u;
                    vertex.tex_coords[0][1]=vertex.tex_coords[1][1]=v;
                }
            }
        }else if(IsEqualGUID(type,TID_D3DRMMeshVertexColors)){
            XFileDataBuffer buffer(child.get());
            if(!buffer.open() || buffer.words()<1) continue;
            const int *data=(const int*)buffer.data();
            const int count=*data++;
            size_t left=buffer.words()-1;
            if(count==vertexCount && count>=0 && (size_t)count<=left/5){
                for(int k=0;k<count;++k){
                    const int vertexIndex=*data++;
                    const float *color=(const float*)data;
                    if(vertexIndex>=0 && vertexIndex<vertexCount)
                        MeshLoader::refVertex(vertexIndex).color=0xff000000|
                            (int(color[0]*255)<<16)|(int(color[1]*255)<<8)|int(color[2]*255);
                    data+=4;left-=5;
                }
            }
        }else if(IsEqualGUID(type,TID_D3DRMMeshNormals)){
            XFileDataBuffer buffer(child.get());
            if(!buffer.open() || buffer.words()<1) continue;
            const int *data=(const int*)buffer.data();
            const int count=*data++;
            if(count==vertexCount && count>=0 && (size_t)count<=(buffer.words()-1)/3){
                const Matrix cofactor=conv_tform.m.cofactor();
                for(int k=0;k<count;++k){
                    Vector normal;
                    memcpy(&normal,data+(size_t)k*3,sizeof(Vector));
                    MeshLoader::refVertex(k).normal=(cofactor*normal).normalized();
                }
                normals=true;
            }
        }
    }

    if(materials.empty()) materials.push_back(Brush());
    for(size_t k=0;k<faces.size();++k){
        const FaceX &face=faces[k];
        const int *data=face.data;
        const int count=*data++;
        if(count<3) continue;
        bool valid=true;
        for(int j=0;j<count;++j){ if(data[j]<0 || data[j]>=vertexCount){ valid=false;break; } }
        if(!valid) continue;
        int triangle[3];
        triangle[0]=data[0];
        for(int j=2;j<count;++j){
            triangle[1]=data[j-1+(flip_tris?1:0)];
            triangle[2]=data[j-(flip_tris?1:0)];
            int materialIndex=face.mat_index;
            if(materialIndex<0 || (size_t)materialIndex>=materials.size()) materialIndex=0;
            MeshLoader::addTriangle(triangle,materials[materialIndex]);
        }
    }

    MeshLoader::endMesh(mesh);
    if(!normals) mesh->updateNormals();
}

static MeshModel *parseFrame(ID3DXFileEnumObject *enumerator,ID3DXFileData *fileData){
    MeshModel *entity=d_new MeshModel();
    const string name=getXFileName(fileData);
    if(name.empty()) return entity;
    entity->setName(name);
    frames_map[name]=entity;

    const SIZE_T count=getChildCount(fileData);
    for(SIZE_T i=0;i<count;++i){
        // Match the legacy loader: frame children are real data objects;
        // references are handled by animation/material parsing instead.
        XFileDataPtr child=getResolvedChild(enumerator,fileData,i,false);
        if(!child) continue;
        GUID type;
        if(!getXFileType(child.get(),type)) continue;

        if(IsEqualGUID(type,TID_D3DRMFrameTransformMatrix)){
            XFileDataBuffer buffer(child.get());
            if(buffer.open() && buffer.size()>=sizeof(D3DMATRIX)){
                D3DMATRIX matrix;
                memcpy(&matrix,buffer.data(),sizeof(matrix));
                Transform transform=Transform(Matrix(
                    Vector(matrix._11,matrix._12,matrix._13),
                    Vector(matrix._21,matrix._22,matrix._23),
                    Vector(matrix._31,matrix._32,matrix._33)),
                    Vector(matrix._41,matrix._42,matrix._43));
                if(conv) transform=conv_tform*transform*-conv_tform;
                entity->setLocalTform(transform);
            }
        }else if(IsEqualGUID(type,TID_D3DRMMesh)){
            if(!animonly) parseMesh(enumerator,child.get(),entity);
        }else if(IsEqualGUID(type,TID_D3DRMFrame)){
            MeshModel *nested=parseFrame(enumerator,child.get());
            nested->setParent(entity);
        }
    }
    return entity;
}

static MeshModel *parseFile(const string &file){
    ID3DXFile *xfile=0;
    ID3DXFileEnumObject *enumerator=0;
    if(FAILED(D3DXFileCreate(&xfile)) || !xfile) return 0;

    if(FAILED(xfile->RegisterTemplates((LPCVOID)D3DRM_XTEMPLATES,(SIZE_T)D3DRM_XTEMPLATE_BYTES))){
        xfile->Release();
        return 0;
    }
    if(FAILED(xfile->CreateEnumObject((LPCVOID)file.c_str(),D3DXF_FILELOAD_FROMFILE,&enumerator)) || !enumerator){
        xfile->Release();
        return 0;
    }

    anim_len=0;
    MeshModel *entity=d_new MeshModel();
    SIZE_T count=0;
    if(SUCCEEDED(enumerator->GetChildren(&count))){
        for(SIZE_T i=0;i<count;++i){
            ID3DXFileData *rawChild=0;
            if(FAILED(enumerator->GetChild(i,&rawChild)) || !rawChild) continue;
            ID3DXFileData *resolved=resolveXFileObject(enumerator,rawChild);
            rawChild->Release();
            XFileDataPtr child(resolved);
            if(!child) continue;

            GUID type;
            if(!getXFileType(child.get(),type)) continue;
            if(IsEqualGUID(type,TID_D3DRMMesh)){
                if(!animonly) parseMesh(enumerator,child.get(),entity);
            }else if(IsEqualGUID(type,TID_D3DRMFrame)){
                MeshModel *nested=parseFrame(enumerator,child.get());
                nested->setParent(entity);
            }else if(IsEqualGUID(type,TID_D3DRMAnimationSet)){
                if(!collapse) parseAnimSet(enumerator,child.get());
            }
        }
    }

    if(!collapse) entity->setAnimator(d_new Animator(entity,anim_len));
    enumerator->Release();
    xfile->Release();
    return entity;
}

MeshModel *Loader_X::load(const string &filename,const Transform &transform,int hint){
    conv_tform=transform;
    conv=flip_tris=false;
    if(conv_tform!=Transform()){
        conv=true;
        if(conv_tform.m.i.cross(conv_tform.m.j).dot(conv_tform.m.k)<0) flip_tris=true;
    }
    collapse=!!(hint&MeshLoader::HINT_COLLAPSE);
    animonly=!!(hint&MeshLoader::HINT_ANIMONLY);

    frames_map.clear();
    MeshModel *entity=parseFile(filename);
    frames_map.clear();
    return entity;
}
