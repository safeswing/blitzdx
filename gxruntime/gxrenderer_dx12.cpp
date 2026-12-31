#include "std.h"
#include "gxrenderer_dx12.h"
#include "gxmesh.h"
#include "gxcanvas.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <ctype.h>
#include <stdlib.h>
#include <math.h>
#include <vector>
#include <map>
#include <set>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

namespace{

const UINT GX_DX12_FRAME_COUNT = 2;
enum{
    GX_DX12_PROFILE_QUERY_COUNT = 8,
    GX_DX12_PROFILE_SCENE_BEGIN = 0,
    GX_DX12_PROFILE_SCENE_END = 1,
    GX_DX12_PROFILE_BLOOM_BEGIN = 2,
    GX_DX12_PROFILE_BLOOM_END = 3,
    GX_DX12_PROFILE_RAYS_BEGIN = 4,
    GX_DX12_PROFILE_RAYS_END = 5,
    GX_DX12_PROFILE_COMPOSITE_BEGIN = 6,
    GX_DX12_PROFILE_COMPOSITE_END = 7
};
// Persistent material descriptors occupy [2, 2047]. The upper descriptor
// range is a per-frame transient arena for immutable 2D texture snapshots.
// Each arena is reset only after that frame slot's fence has completed.
const UINT GX_DX12_PERSISTENT_DESCRIPTOR_LIMIT = 2048;
const UINT GX_DX12_TRANSIENT_DESCRIPTOR_BASE = 2048;
const UINT GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME = 2048;
const UINT GX_DX12_POSTFX_DESCRIPTOR_BASE = GX_DX12_TRANSIENT_DESCRIPTOR_BASE +
    GX_DX12_FRAME_COUNT * GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME;
const UINT GX_DX12_SRV_DESCRIPTOR_COUNT = GX_DX12_POSTFX_DESCRIPTOR_BASE +
    GX_DX12_FRAME_COUNT * 7 + 2;
const UINT GX_DX12_SHADOW_DESCRIPTOR_INDEX = GX_DX12_POSTFX_DESCRIPTOR_BASE +
    GX_DX12_FRAME_COUNT * 7 + 1;

struct gxDX12MeshVertex{
    FLOAT position[3];
    FLOAT color[4];
    FLOAT normal[3];
    FLOAT texcoord0[2];
    FLOAT texcoord1[2];
};
static_assert(sizeof(gxDX12MeshVertex)==56, "DX12 two-channel textured mesh vertex stride must remain 56 bytes");

struct gxDX12LightConstants{
    FLOAT positionType[4];       // view-space position.xyz, type.w
    FLOAT directionRange[4];     // view-space direction.xyz, range.w
    FLOAT diffuseColor[4];       // rgb, enabled.w
    FLOAT specularColor[4];      // rgb, reserved.w
    FLOAT attenuation[4];        // constant, linear, quadratic, spot falloff
    FLOAT spotCones[4];          // inner cosine, outer cosine, reserved, reserved
};

// Stage 13 uses a per-draw CBV instead of root constants. This leaves room
// for eight full-featured lights and fog while keeping the root signature
// comfortably below D3D12's 64-DWORD limit.
struct gxDX12DrawConstants{
    FLOAT worldViewProjection[16];
    FLOAT worldView[16];
    FLOAT normalMatrix[12];
    FLOAT materialColor[4];
    FLOAT materialParameters[4]; // specular strength, exponent, reserved, reserved
    FLOAT ambient[4];            // rgb, active light count
    FLOAT fogColor[4];
    FLOAT fogParameters[4];      // mode, start, end, density
    FLOAT renderOptions[4];      // alpha-test, alpha-reference, textured, texture blend
    FLOAT textureOptions[4];     // retained for layout continuity; stage data follows
    FLOAT renderFeatures[4];     // Blitz3D FX flags
    FLOAT pbrMapIntensities[4];  // base, normal, roughness, AO map strengths
    FLOAT textureStageOptions[8][4]; // blend, sampler, packed flags, mapping type
    FLOAT textureMatrices[8][16]; // row-major UV transforms
    FLOAT viewToWorld[16];       // cube-map direction conversion
    gxDX12LightConstants lights[8];
    FLOAT shadowViewProjection[3][16];
    FLOAT shadowCascadeSplits[4]; // view depth split 0..2, primary directional light index
    FLOAT shadowParameters[4];   // strength, depth bias, PCF radius, inverse map size
};
static_assert(sizeof(gxDX12LightConstants)==24*sizeof(FLOAT), "DX12 light constant layout changed");
static_assert(sizeof(gxDX12DrawConstants)==504*sizeof(FLOAT), "DX12 draw constant-buffer layout changed");

struct gxDX12QueuedDraw{
    const gxMesh *mesh;
    int firstVertex,vertexCount,firstTriangle,triangleCount;
    FLOAT world[4][4],view[4][4],projection[4][4];
    FLOAT ambient[3],material[4],shininess,roughness,metallic;
    gxDX12Light lights[8];
    UINT lightCount;
    FLOAT fogColor[3],fogStart,fogEnd,fogDensity;
    int fogMode,textureStageCount,renderFeatures,blendMode,depthMode;
    bool alphaTest;
    FLOAT alphaReference;
    gxDX12TextureStage textureStages[8];
    D3D12_VIEWPORT viewport;
    D3D12_RECT scissor;
};

const char gxDX12MeshShader[] =
    "Texture2D gTexture0 : register(t0); Texture2D gTexture1 : register(t1);\n"
    "Texture2D gTexture2 : register(t2); Texture2D gTexture3 : register(t3);\n"
    "Texture2D gTexture4 : register(t4); Texture2D gTexture5 : register(t5);\n"
    "Texture2D gTexture6 : register(t6); Texture2D gTexture7 : register(t7);\n"
    "TextureCube gCube0 : register(t8); TextureCube gCube1 : register(t9);\n"
    "TextureCube gCube2 : register(t10); TextureCube gCube3 : register(t11);\n"
    "TextureCube gCube4 : register(t12); TextureCube gCube5 : register(t13);\n"
    "TextureCube gCube6 : register(t14); TextureCube gCube7 : register(t15);\n"
    "Texture2DArray<float> gShadowMaps : register(t16);\n"
    "struct LightData { float4 positionType; float4 directionRange; float4 diffuseColor; float4 specularColor; float4 attenuation; float4 spotCones; };\n"
    "SamplerState gSampler0 : register(s0); SamplerState gSampler1 : register(s1);\n"
    "SamplerState gSampler2 : register(s2); SamplerState gSampler3 : register(s3);\n"
    "SamplerState gSampler4 : register(s4); SamplerState gSampler5 : register(s5);\n"
    "SamplerState gSampler6 : register(s6); SamplerState gSampler7 : register(s7);\n"
    "SamplerState gSampler8 : register(s8); SamplerState gSampler9 : register(s9);\n"
    "SamplerState gSampler10 : register(s10); SamplerState gSampler11 : register(s11);\n"
    "SamplerState gSampler12 : register(s12); SamplerState gSampler13 : register(s13);\n"
    "SamplerState gSampler14 : register(s14); SamplerState gSampler15 : register(s15);\n"
    "#define BLITZ_SAMPLE_2D(T,U,S) ((S)==0 ? T.Sample(gSampler0,U) : (S)==1 ? T.Sample(gSampler1,U) : (S)==2 ? T.Sample(gSampler2,U) : (S)==3 ? T.Sample(gSampler3,U) : (S)==4 ? T.Sample(gSampler4,U) : (S)==5 ? T.Sample(gSampler5,U) : (S)==6 ? T.Sample(gSampler6,U) : (S)==7 ? T.Sample(gSampler7,U) : (S)==8 ? T.Sample(gSampler8,U) : (S)==9 ? T.Sample(gSampler9,U) : (S)==10 ? T.Sample(gSampler10,U) : (S)==11 ? T.Sample(gSampler11,U) : (S)==12 ? T.Sample(gSampler12,U) : (S)==13 ? T.Sample(gSampler13,U) : (S)==14 ? T.Sample(gSampler14,U) : T.Sample(gSampler15,U))\n"
    "#define BLITZ_SAMPLE_CUBE(T,D,S) ((S)==0 ? T.Sample(gSampler0,D) : (S)==1 ? T.Sample(gSampler1,D) : (S)==2 ? T.Sample(gSampler2,D) : (S)==3 ? T.Sample(gSampler3,D) : (S)==4 ? T.Sample(gSampler4,D) : (S)==5 ? T.Sample(gSampler5,D) : (S)==6 ? T.Sample(gSampler6,D) : (S)==7 ? T.Sample(gSampler7,D) : (S)==8 ? T.Sample(gSampler8,D) : (S)==9 ? T.Sample(gSampler9,D) : (S)==10 ? T.Sample(gSampler10,D) : (S)==11 ? T.Sample(gSampler11,D) : (S)==12 ? T.Sample(gSampler12,D) : (S)==13 ? T.Sample(gSampler13,D) : (S)==14 ? T.Sample(gSampler14,D) : T.Sample(gSampler15,D))\n"
    "cbuffer Scene : register(b0) {\n"
    " row_major float4x4 gWorldViewProjection;\n"
    " row_major float4x4 gWorldView;\n"
    " row_major float3x3 gNormalMatrix;\n"
    " float4 gMaterialColor;\n"
    " float4 gMaterialParameters;\n"
    " float4 gAmbient;\n"
    " float4 gFogColor;\n"
    " float4 gFogParameters;\n"
    " float4 gRenderOptions;\n"
    " float4 gTextureOptions;\n"
    " float4 gRenderFeatures;\n"
    " float4 gPbrMapIntensities;\n"
    " float4 gTextureStageOptions[8];\n"
    " row_major float4x4 gTextureMatrices[8];\n"
    " row_major float4x4 gViewToWorld;\n"
    " LightData gLights[8];\n"
    " row_major float4x4 gShadowViewProjection[3]; float4 gShadowCascadeSplits; float4 gShadowParameters;\n"
    "};\n"
    "struct VSInput { float3 position : POSITION; float4 color : COLOR; float3 normal : NORMAL; float2 texcoord0 : TEXCOORD0; float2 texcoord1 : TEXCOORD1; };\n"
    "struct PSInput { float4 position : SV_POSITION; float4 color : COLOR; float3 normal : NORMAL; float2 texcoord0 : TEXCOORD0; float2 texcoord1 : TEXCOORD1; float3 viewPosition : TEXCOORD2; };\n"
    "PSInput VSMain(VSInput input) {\n"
    " PSInput output;\n"
    " output.position = mul(float4(input.position, 1.0f), gWorldViewProjection);\n"
    " output.viewPosition = mul(float4(input.position, 1.0f), gWorldView).xyz;\n"
    " output.color = input.color;\n"
    " output.normal = normalize(mul(input.normal, gNormalMatrix));\n"
    " output.texcoord0 = input.texcoord0;\n"
    " output.texcoord1 = input.texcoord1;\n"
    " return output;\n"
    "}\n"
    "float4 sample2DStage(int stage,float2 uv,int samplerIndex) {\n"
    " if(stage==0) return BLITZ_SAMPLE_2D(gTexture0,uv,samplerIndex);\n"
    " if(stage==1) return BLITZ_SAMPLE_2D(gTexture1,uv,samplerIndex);\n"
    " if(stage==2) return BLITZ_SAMPLE_2D(gTexture2,uv,samplerIndex);\n"
    " if(stage==3) return BLITZ_SAMPLE_2D(gTexture3,uv,samplerIndex);\n"
    " if(stage==4) return BLITZ_SAMPLE_2D(gTexture4,uv,samplerIndex);\n"
    " if(stage==5) return BLITZ_SAMPLE_2D(gTexture5,uv,samplerIndex);\n"
    " if(stage==6) return BLITZ_SAMPLE_2D(gTexture6,uv,samplerIndex);\n"
    " return BLITZ_SAMPLE_2D(gTexture7,uv,samplerIndex);\n"
    "}\n"
    "float4 sampleCubeStage(int stage,float3 direction,int samplerIndex) {\n"
    " if(stage==0) return BLITZ_SAMPLE_CUBE(gCube0,direction,samplerIndex);\n"
    " if(stage==1) return BLITZ_SAMPLE_CUBE(gCube1,direction,samplerIndex);\n"
    " if(stage==2) return BLITZ_SAMPLE_CUBE(gCube2,direction,samplerIndex);\n"
    " if(stage==3) return BLITZ_SAMPLE_CUBE(gCube3,direction,samplerIndex);\n"
    " if(stage==4) return BLITZ_SAMPLE_CUBE(gCube4,direction,samplerIndex);\n"
    " if(stage==5) return BLITZ_SAMPLE_CUBE(gCube5,direction,samplerIndex);\n"
    " if(stage==6) return BLITZ_SAMPLE_CUBE(gCube6,direction,samplerIndex);\n"
    " return BLITZ_SAMPLE_CUBE(gCube7,direction,samplerIndex);\n"
    "}\n"
    "int findDirect12Map(int mappingType) { [unroll] for(int stage=0;stage<8;++stage) if((int)gTextureStageOptions[stage].w==mappingType) return stage; return -1; }\n"
    "float2 direct12MapUV(int stage,PSInput input) { float4 options=gTextureStageOptions[stage]; int flags=(int)options.z; float2 uv=((flags&2)!=0)?input.texcoord1:input.texcoord0; return mul(float4(uv,0.0f,1.0f),gTextureMatrices[stage]).xy; }\n"
    "float4 sampleDirect12Map(int stage,PSInput input) { float4 options=gTextureStageOptions[stage]; return sample2DStage(stage,direct12MapUV(stage,input),(int)options.y); }\n"
    "float direct12MapChannel(float4 color,int channel) { if(channel==1) return color.g; if(channel==2) return color.b; if(channel==3) return color.a; return color.r; }\n"
    "float3 applyDirect12NormalMap(PSInput input,float3 normal) {\n"
    " int stage=findDirect12Map(8); if(stage<0) return normal;\n"
    " float2 uv=direct12MapUV(stage,input); float2 uvDx=ddx(uv),uvDy=ddy(uv); float determinant=uvDx.x*uvDy.y-uvDx.y*uvDy.x;\n"
    " if(abs(determinant)<1.0e-8f) return normal; float3 mapNormal=sampleDirect12Map(stage,input).xyz*2.0f-1.0f; mapNormal.xy*=gPbrMapIntensities.y;\n"
    " float3 dpDx=ddx(input.viewPosition),dpDy=ddy(input.viewPosition);\n"
    " float3 tangent=normalize((dpDx*uvDy.y-dpDy*uvDx.y)/determinant); tangent=normalize(tangent-normal*dot(normal,tangent));\n"
    " float3 bitangent=normalize((-dpDx*uvDy.x+dpDy*uvDx.x)/determinant); bitangent=normalize(bitangent-normal*dot(normal,bitangent)-tangent*dot(tangent,bitangent));\n"
    " return normalize(tangent*mapNormal.x+bitangent*mapNormal.y+normal*mapNormal.z); }\n"
    "float4 applyTextureStage(float4 currentColor,int stage,PSInput input,float3 normal,float3 viewDirection) {\n"
    " float4 options=gTextureStageOptions[stage];\n"
    " int mappingType=(int)options.w;\n"
    " if(mappingType==0) return currentColor;\n"
    " if(mappingType==7) { float4 texel=sampleDirect12Map(stage,input); currentColor.rgb*=texel.rgb*gPbrMapIntensities.x; currentColor.a*=texel.a; return currentColor; }\n"
    " if(mappingType>=8 && mappingType<=10) return currentColor;\n"
    " int optionFlags=(int)options.z;\n"
    " int samplerIndex=(int)options.y;\n"
    " float4 texel;\n"
    " if(mappingType==1) {\n"
    "  float2 uv=((optionFlags&2)!=0)?input.texcoord1:input.texcoord0;\n"
    "  uv=mul(float4(uv,0.0f,1.0f),gTextureMatrices[stage]).xy;\n"
    "  texel=sample2DStage(stage,uv,samplerIndex);\n"
    "  if((optionFlags&8)!=0 && all(abs(texel.rgb-gTextureOptions.yzw)<=0.5f/255.0f)) clip(-1.0f);\n"
    " } else if(mappingType==5) {\n"
    "  // input.viewPosition and the interpolated normal are both camera-space.\n"
    "  // Sphere-map projection takes the incident vector from the surface toward\n"
    "  // the camera. Using camera-to-surface here drives the front pole toward\n"
    "  // R.z=-1, where the sphere-map denominator becomes singular.\n"
    "  float incidentLengthSquared=dot(input.viewPosition,input.viewPosition);\n"
    "  float3 incident=(incidentLengthSquared>1.0e-8f)?-input.viewPosition*rsqrt(incidentLengthSquared):float3(0.0f,0.0f,-1.0f);\n"
    "  float normalLengthSquared=dot(normal,normal);\n"
    "  float3 cameraNormal=(normalLengthSquared>1.0e-8f)?normal*rsqrt(normalLengthSquared):float3(0.0f,0.0f,1.0f);\n"
    "  float3 reflected=normalize(incident-2.0f*dot(cameraNormal,incident)*cameraNormal);\n"
    "  float m=2.0f*sqrt(max(dot(reflected.xy,reflected.xy)+(reflected.z+1.0f)*(reflected.z+1.0f),1.0e-8f));\n"
    "  float2 sphereUV=float2(reflected.x/m+0.5f,reflected.y/m+0.5f);\n"
    "  // Sphere-map UVs are generated from the camera-space reflection vector.\n"
    "  // Deliberately do not apply the ordinary texture matrix here: RotateTexture\n"
    "  // belongs to passthrough UV stages and must not rotate generated sphere UVs.\n"
    "  texel=sample2DStage(stage,sphereUV,samplerIndex);\n"
    " } else {\n"
    "  float3 cubeDirection;\n"
    "  if(mappingType==3) cubeDirection=normal;\n"
    "  else if(mappingType==4) cubeDirection=input.viewPosition;\n"
    "  else cubeDirection=reflect(-viewDirection,normal);\n"
    "  if((optionFlags&4)==0) cubeDirection=mul(float4(cubeDirection,(mappingType==4)?1.0f:0.0f),gViewToWorld).xyz;\n"
    "  texel=sampleCubeStage(stage,normalize(cubeDirection),samplerIndex);\n"
    " }\n"
    " if((optionFlags&1)==0) texel.a=1.0f;\n"
    " int operation=(int)options.x;\n"
    " if((optionFlags&16)!=0) { currentColor.rgb*=texel.rgb; }\n"
    " else if(operation==0) { currentColor.rgb=texel.rgb; currentColor.a*=texel.a; }\n"
    " else if(operation==1) { currentColor.rgb=lerp(currentColor.rgb,texel.rgb,texel.a); currentColor.a*=texel.a; }\n"
    " else if(operation==2) { currentColor.rgb*=texel.rgb; currentColor.a*=texel.a; }\n"
    " else if(operation==3) { currentColor.rgb=saturate(currentColor.rgb+texel.rgb); currentColor.a*=texel.a; }\n"
    " else if(operation==4) { float dotValue=saturate(dot(currentColor.rgb*2.0f-1.0f,texel.rgb*2.0f-1.0f)*0.5f+0.5f); currentColor.rgb=dotValue.xxx; currentColor.a*=texel.a; }\n"
    " else if(operation==5) { currentColor.rgb=saturate(currentColor.rgb*texel.rgb*2.0f); currentColor.a*=texel.a; }\n"
    " else { currentColor.rgb*=texel.rgb; currentColor.a*=texel.a; }\n"
    " return currentColor;\n"
    "}\n"
    "float sampleDirectionalShadow(PSInput input) {\n"
    " if(gShadowParameters.x<=0.0001f || gShadowCascadeSplits.w<0.0f) return 1.0f;\n"
    " float depth=abs(input.viewPosition.z); if(depth>gShadowCascadeSplits.z) return 1.0f;\n"
    " int cascade=(depth<=gShadowCascadeSplits.x)?0:((depth<=gShadowCascadeSplits.y)?1:2);\n"
    " float3 worldPosition=mul(float4(input.viewPosition,1.0f),gViewToWorld).xyz;\n"
    " float4 shadowPosition=mul(float4(worldPosition,1.0f),gShadowViewProjection[cascade]);\n"
    " if(shadowPosition.w<=0.00001f) return 1.0f; float3 projected=shadowPosition.xyz/shadowPosition.w;\n"
    " float2 uv=float2(projected.x*0.5f+0.5f,0.5f-projected.y*0.5f);\n"
    " if(any(uv<0.0f) || any(uv>1.0f) || projected.z<0.0f || projected.z>1.0f) return 1.0f;\n"
    " uv*=1024.0f*gShadowParameters.w;\n"
    " float radius=max(gShadowParameters.z,0.0f)*gShadowParameters.w; float compareDepth=projected.z-gShadowParameters.y;\n"
    " float visibility=0.0f; [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x)\n"
    "  visibility+=(compareDepth<=gShadowMaps.SampleLevel(gSampler3,float3(uv+float2(x,y)*radius,cascade),0))?1.0f:0.0f;\n"
    " return lerp(1.0f,visibility/9.0f,saturate(gShadowParameters.x)); }\n"
    "struct PSOutput { float4 color : SV_TARGET0; float2 material : SV_TARGET1; };\n"
    "PSOutput PSMain(PSInput input) {\n"
    " int featureFlags=(int)gRenderFeatures.x;\n"
    " float4 vertexColor=input.color;\n"
    " if((featureFlags&2)==0) vertexColor.rgb=1.0f;\n"
    " if((featureFlags&32)==0) vertexColor.a=1.0f;\n"
    " float4 baseColor=float4(vertexColor.rgb*gMaterialColor.rgb,vertexColor.a*gMaterialColor.a);\n"
    " float3 n=normalize(input.normal);\n"
    " if((featureFlags&4)!=0){\n"
    "  float3 faceNormal=normalize(cross(ddx(input.viewPosition),ddy(input.viewPosition)));\n"
    "  if(dot(faceNormal,n)<0.0f) faceNormal=-faceNormal;\n"
    "  n=faceNormal;\n"
    " }\n"
    " float3 viewDirection=normalize(-input.viewPosition);\n"
    " int stageCount=(int)gRenderOptions.z;\n"
    " [loop] for(int stage=0;stage<stageCount && stage<8;++stage) baseColor=applyTextureStage(baseColor,stage,input,n,viewDirection);\n"
    " if(gRenderOptions.x>0.5f) clip(baseColor.a-gRenderOptions.y-0.000001f);\n"
    " bool pbrEnabled=(featureFlags&131072)!=0; float roughness=saturate(gMaterialParameters.z); float ao=1.0f;\n"
    " if(pbrEnabled){ int roughnessStage=findDirect12Map(9); if(roughnessStage>=0){ int channel=((int)gTextureStageOptions[roughnessStage].z>>5)&3; float roughnessSample=direct12MapChannel(sampleDirect12Map(roughnessStage,input),channel); roughness=saturate(roughness*roughnessSample*gPbrMapIntensities.z); }\n"
    "  int aoStage=findDirect12Map(10); if(aoStage>=0){ int channel=((int)gTextureStageOptions[aoStage].z>>5)&3; float aoSample=saturate(direct12MapChannel(sampleDirect12Map(aoStage,input),channel)); ao=pow(aoSample,max(gPbrMapIntensities.w,1.0f)); }\n"
    "  n=applyDirect12NormalMap(input,n); }\n"
    " float3 litColor;\n"
    " if((featureFlags&1)!=0) litColor=baseColor.rgb;\n"
    " else if(pbrEnabled){\n"
    "  const float PI=3.14159265359f; float metallic=saturate(gMaterialParameters.w);\n"
    "  float nDotV=max(saturate(dot(n,viewDirection)),0.0001f); float alpha=max(roughness*roughness,0.0025f); float alpha2=alpha*alpha;\n"
    "  float3 f0=lerp(float3(0.04f,0.04f,0.04f),baseColor.rgb,metallic);\n"
    "  litColor=baseColor.rgb*(1.0f-metallic)*gAmbient.rgb*ao;\n"
    "  int lightCount=(int)gAmbient.a;\n"
    "  [loop] for(int i=0;i<lightCount && i<8;++i){ float3 toLight; float attenuation=1.0f; float lightType=gLights[i].positionType.w;\n"
    "   if(lightType<0.5f) toLight=normalize(-gLights[i].directionRange.xyz);\n"
    "   else { float3 delta=gLights[i].positionType.xyz-input.viewPosition; float distanceToLight=length(delta); float range=gLights[i].directionRange.w;\n"
    "    if(distanceToLight<=0.0001f || (range>0.0f && distanceToLight>range)) continue; toLight=delta/max(distanceToLight,0.0001f);\n"
    "    float denominator=gLights[i].attenuation.x+gLights[i].attenuation.y*distanceToLight+gLights[i].attenuation.z*distanceToLight*distanceToLight; attenuation=saturate(1.0f/max(denominator,0.0001f));\n"
    "    if(lightType>1.5f){ float coneCosine=dot(normalize(-delta),normalize(gLights[i].directionRange.xyz)); float innerCosine=gLights[i].spotCones.x; float outerCosine=gLights[i].spotCones.y;\n"
    "     float cone=saturate((coneCosine-outerCosine)/max(innerCosine-outerCosine,0.0001f)); attenuation*=pow(cone,max(gLights[i].attenuation.w,0.0001f)); } }\n"
    "   float shadowVisibility=(i==(int)gShadowCascadeSplits.w && lightType<0.5f)?sampleDirectionalShadow(input):1.0f; float nDotL=saturate(dot(n,toLight));\n"
    "   if(nDotL>0.0f){ float3 halfVector=normalize(toLight+viewDirection); float nDotH=saturate(dot(n,halfVector)); float vDotH=saturate(dot(viewDirection,halfVector));\n"
    "    float denominator=nDotH*nDotH*(alpha2-1.0f)+1.0f; float distribution=alpha2/max(PI*denominator*denominator,0.000001f);\n"
    "    float k=(roughness+1.0f)*(roughness+1.0f)*0.125f; float geometryV=nDotV/(nDotV*(1.0f-k)+k); float geometryL=nDotL/(nDotL*(1.0f-k)+k);\n"
    "    float fresnelWeight=pow(1.0f-vDotH,5.0f); float3 fresnel=f0+(1.0f-f0)*fresnelWeight;\n"
    "    float3 specular=distribution*geometryV*geometryL*fresnel/max(4.0f*nDotV*nDotL,0.0001f);\n"
    "    float3 diffuse=(1.0f-fresnel)*(1.0f-metallic)*baseColor.rgb/PI;\n"
    "    litColor+=(diffuse+specular)*gLights[i].diffuseColor.rgb*nDotL*attenuation*shadowVisibility; }\n"
    "  } if((featureFlags&32768)!=0) litColor+=baseColor.rgb;\n"
    " }\n"
    " else {\n"
    "  litColor=baseColor.rgb*gAmbient.rgb;\n"
    "  int lightCount=(int)gAmbient.a;\n"
    "  [loop] for(int i=0;i<lightCount && i<8;++i) {\n"
    "   float3 toLight; float attenuation=1.0f;\n"
    "   float lightType=gLights[i].positionType.w;\n"
    "   if(lightType<0.5f) toLight=normalize(-gLights[i].directionRange.xyz);\n"
    "   else {\n"
    "    float3 delta=gLights[i].positionType.xyz-input.viewPosition;\n"
    "    float distanceToLight=length(delta);\n"
    "    float range=gLights[i].directionRange.w;\n"
    "    if(distanceToLight<=0.0001f || (range>0.0f && distanceToLight>range)) continue;\n"
    "    toLight=delta/max(distanceToLight,0.0001f);\n"
    "    float denominator=gLights[i].attenuation.x+gLights[i].attenuation.y*distanceToLight+gLights[i].attenuation.z*distanceToLight*distanceToLight;\n"
    "    attenuation=saturate(1.0f/max(denominator,0.0001f));\n"
    "    if(lightType>1.5f) {\n"
    "     float coneCosine=dot(normalize(-delta),normalize(gLights[i].directionRange.xyz));\n"
    "     float innerCosine=gLights[i].spotCones.x; float outerCosine=gLights[i].spotCones.y;\n"
    "     float cone=saturate((coneCosine-outerCosine)/max(innerCosine-outerCosine,0.0001f));\n"
    "     attenuation*=pow(cone,max(gLights[i].attenuation.w,0.0001f));\n"
    "    }\n"
    "   }\n"
    "   float shadowVisibility=(i==(int)gShadowCascadeSplits.w && lightType<0.5f)?sampleDirectionalShadow(input):1.0f;\n"
    "   float diffuseAmount=saturate(dot(n,toLight))*shadowVisibility;\n"
    "   litColor+=baseColor.rgb*gLights[i].diffuseColor.rgb*diffuseAmount*attenuation;\n"
    "   if(gMaterialParameters.x>0.0f && diffuseAmount>0.0f) {\n"
    "    float3 halfVector=normalize(toLight+viewDirection);\n"
    "    float specularAmount=pow(saturate(dot(n,halfVector)),max(gMaterialParameters.y,1.0f));\n"
    "    litColor+=gLights[i].specularColor.rgb*specularAmount*gMaterialParameters.x*attenuation*shadowVisibility;\n"
    "   }\n"
    "  }\n"
    "  if((featureFlags&32768)!=0) litColor+=baseColor.rgb;\n"
    " }\n"
    " int fogMode=(int)gFogParameters.x;\n"
    " if(fogMode!=0 && (featureFlags&8)==0) {\n"
    "  float fogDistance=abs(input.viewPosition.z); float fogFactor=1.0f;\n"
    "  if(fogMode==1) fogFactor=saturate((gFogParameters.z-fogDistance)/max(gFogParameters.z-gFogParameters.y,0.0001f));\n"
    "  else if(fogMode==2) fogFactor=saturate(exp(-gFogParameters.w*fogDistance));\n"
    "  else if(fogMode==3) { float value=gFogParameters.w*fogDistance; fogFactor=saturate(exp(-(value*value))); }\n"
    "  litColor=lerp(gFogColor.rgb,litColor,fogFactor);\n"
    " }\n"
    " PSOutput output; output.color=float4(litColor,baseColor.a);\n"
    " output.material=(baseColor.a>=0.999f)?float2(roughness,saturate(gMaterialParameters.w)):float2(1.0f,0.0f);\n"
    " return output;\n"
    "}\n"
    "PSInput VSShadow(VSInput input) { PSInput output; output.position=mul(float4(input.position,1.0f),gWorldViewProjection);\n"
    " output.viewPosition=mul(float4(input.position,1.0f),gWorldView).xyz; output.color=input.color;\n"
    " output.normal=normalize(mul(input.normal,gNormalMatrix)); output.texcoord0=input.texcoord0; output.texcoord1=input.texcoord1; return output; }\n"
    "void PSShadow(PSInput input) { int flags=(int)gRenderFeatures.x; float4 vertexColor=input.color;\n"
    " if((flags&2)==0) vertexColor.rgb=1.0f; if((flags&32)==0) vertexColor.a=1.0f;\n"
    " float4 baseColor=float4(vertexColor.rgb*gMaterialColor.rgb,vertexColor.a*gMaterialColor.a);\n"
    " float3 normal=normalize(input.normal); float3 viewDirection=normalize(-input.viewPosition);\n"
    " int stageCount=(int)gRenderOptions.z; [loop] for(int stage=0;stage<stageCount && stage<8;++stage)\n"
    "  baseColor=applyTextureStage(baseColor,stage,input,normal,viewDirection);\n"
    " if(gRenderOptions.x>0.5f) clip(baseColor.a-gRenderOptions.y-0.000001f); }\n"
    ;

// Lightweight fullscreen post-processing shader. The scene and bloom images
// remain in linear RGBA16F until the final composite to the SDR swapchain.
const char gxDX12PostFXShader[] =
    "Texture2D gScene : register(t0); Texture2D gBloom : register(t1); Texture2D gDirt : register(t2); Texture2D<float> gDepth : register(t3); Texture2D gOverlay : register(t4); Texture2D<float2> gMaterial : register(t5); TextureCube gSSRProbe : register(t6); Texture2D gSSRHistory : register(t7); Texture2D gSSRHistoryMeta : register(t8); Texture2D gGodRaysHistory : register(t9); Texture2D gGodRays : register(t10);\n"
    "SamplerState gLinearClamp : register(s0); SamplerState gPointClamp : register(s1);\n"
    "cbuffer PostFX : register(b0) {\n"
    " float4 gHdr0; float4 gHdr1; float4 gHdr2; float4 gHdrWhiteBalance; float4 gHdrTint;\n"
    " float4 gBloom0; float4 gBloomTintClamp; float4 gBloomExtra;\n"
    " float4 gVignette0; float4 gVignette1; float4 gVignetteColor;\n"
    " float4 gCA0; float4 gCA1; float4 gCA2; float4 gFXAA; float4 gScreen;\n"
    " float4 gDOF0; float4 gDOF1; float4 gDOF2; float4 gDOF3; float4 gDepthParams;\n"
    " float4 gMotion0; float4 gMotion1; float4 gMotion2;\n"
    " float4 gSSR0; float4 gSSR1; float4 gSSR2;\n"
    " float4 gSSRView0; float4 gSSRView1; float4 gSSRView2; float4 gSSR3;\n"
    " float4 gGodRays0; float4 gGodRays1; float4 gGodRays2; float4 gGodRays3; };\n"
    "struct VSOutput { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };\n"
    "VSOutput VSMain(uint vertexId : SV_VertexID) {\n"
    " VSOutput o; float2 uv=(vertexId==0)?float2(0,0):((vertexId==1)?float2(2,0):float2(0,2));\n"
    " o.position=float4(uv.x*2.0f-1.0f,1.0f-uv.y*2.0f,0.0f,1.0f); o.uv=uv; return o; }\n"
    "float luminance(float3 c) { return dot(c,float3(0.2126f,0.7152f,0.0722f)); }\n"
    "float3 thresholdBright(float3 c) {\n"
    " float l=max(luminance(c),0.0f); float clampValue=max(gBloomTintClamp.w,0.01f);\n"
    " c*=min(1.0f,clampValue/max(l,0.0001f)); l=min(l,clampValue);\n"
    " float threshold=max(gBloom0.y,0.0001f); float knee=max(threshold*saturate(gBloom0.z),0.0001f);\n"
    " float soft=saturate((l-threshold+knee)/(2.0f*knee));\n"
    " float contribution=max(l-threshold,0.0f)+soft*soft*knee; return c*(contribution/max(l,0.0001f)); }\n"
    "float4 BloomPS(VSOutput input) : SV_TARGET {\n"
    " float2 d=gScreen.xy*2.0f*max(gBloom0.w,0.25f); d.x*=1.0f+max(gBloomExtra.x,0.0f); float3 sum=0.0f;\n"
    " sum+=thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(-d.x,-d.y)).rgb);\n"
    " sum+=2.0f*thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(0,-d.y)).rgb);\n"
    " sum+=thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(d.x,-d.y)).rgb);\n"
    " sum+=2.0f*thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(-d.x,0)).rgb);\n"
    " sum+=4.0f*thresholdBright(gScene.Sample(gLinearClamp,input.uv).rgb);\n"
    " sum+=2.0f*thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(d.x,0)).rgb);\n"
    " sum+=thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(-d.x,d.y)).rgb);\n"
    " sum+=2.0f*thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(0,d.y)).rgb);\n"
    " sum+=thresholdBright(gScene.Sample(gLinearClamp,input.uv+float2(d.x,d.y)).rgb);\n"
    " return float4(sum*(1.0f/16.0f),1.0f); }\n"
    "float3 acesToneMap(float3 x) { return saturate((x*(2.51f*x+0.03f))/(x*(2.43f*x+0.59f)+0.14f)); }\n"
    "float3 applyFXAA(float2 uv,float3 color) {\n"
    " if(gFXAA.x<0.5f) return color;\n"
    " float2 px=gScreen.xy;\n"
    " float3 nw=gScene.Sample(gLinearClamp,saturate(uv+float2(-px.x,-px.y))).rgb;\n"
    " float3 ne=gScene.Sample(gLinearClamp,saturate(uv+float2(px.x,-px.y))).rgb;\n"
    " float3 sw=gScene.Sample(gLinearClamp,saturate(uv+float2(-px.x,px.y))).rgb;\n"
    " float3 se=gScene.Sample(gLinearClamp,saturate(uv+float2(px.x,px.y))).rgb;\n"
    " float lM=luminance(gScene.Sample(gLinearClamp,uv).rgb);\n"
    " float lNW=luminance(nw),lNE=luminance(ne),lSW=luminance(sw),lSE=luminance(se);\n"
    " float lMin=min(lM,min(min(lNW,lNE),min(lSW,lSE)));\n"
    " float lMax=max(lM,max(max(lNW,lNE),max(lSW,lSE)));\n"
    " float contrast=lMax-lMin; if(contrast<max(gFXAA.w,lMax*gFXAA.z)) return color;\n"
    " float2 dir=float2(-((lNW+lNE)-(lSW+lSE)),((lNW+lSW)-(lNE+lSE)));\n"
    " float reduce=max((lNW+lNE+lSW+lSE)*0.25f*gFXAA.y,1.0f/128.0f);\n"
    " dir=clamp(dir/(min(abs(dir.x),abs(dir.y))+reduce),float2(-8,-8),float2(8,8))*px;\n"
    " float3 a=0.5f*(gScene.Sample(gLinearClamp,saturate(uv+dir*(1.0f/3.0f-0.5f))).rgb+gScene.Sample(gLinearClamp,saturate(uv+dir*(2.0f/3.0f-0.5f))).rgb);\n"
    " float3 b=a*0.5f+0.25f*(gScene.Sample(gLinearClamp,saturate(uv+dir*-0.5f)).rgb+gScene.Sample(gLinearClamp,saturate(uv+dir*0.5f)).rgb);\n"
    " float lb=luminance(b); float3 result=(lb<lMin || lb>lMax)?a:b; return lerp(color,result,saturate(gFXAA.y)); }\n"
    "float linearDepth(float rawDepth) { return abs(gDepthParams.x)/max(abs(rawDepth-gDepthParams.y),0.00001f); }\n"
    "float3 applyDOF(float2 uv,float3 baseColor) {\n"
    " if(gDOF0.x<0.5f || gDOF0.y<=0.0001f) return baseColor;\n"
    " float sceneZ=linearDepth(gDepth.Sample(gLinearClamp,uv));\n"
    " float focusZ=gDOF0.z; if(gDOF1.x>0.5f) { float sampledFocus=linearDepth(gDepth.Sample(gLinearClamp,saturate(gDOF1.yz))); focusZ=lerp(gDOF0.z,sampledFocus,saturate(gDOF1.w*0.2f)); }\n"
    " float side=(sceneZ<focusZ)?gDOF2.z:gDOF2.w; float fStop=max(gDOF0.w,0.7f);\n"
    " float coc=saturate(abs(sceneZ-focusZ)/max(sceneZ,0.1f)*gDOF0.y*gDOF2.x*(5.0f/fStop)*side);\n"
    " float radius=min(coc*gDOF2.y,gDOF2.y); if(radius<0.35f) return baseColor;\n"
    " float2 px=gScreen.xy*radius; px.x*=1.0f+gDOF3.w; float3 accum=baseColor; float total=1.0f;\n"
    " const float2 taps[8]={float2(1,0),float2(-1,0),float2(0,1),float2(0,-1),float2(0.7071f,0.7071f),float2(-0.7071f,0.7071f),float2(0.7071f,-0.7071f),float2(-0.7071f,-0.7071f)};\n"
    " [unroll] for(int i=0;i<8;++i) { float angle=atan2(taps[i].y,taps[i].x); float blades=max(gDOF3.z,3.0f); float polygon=0.78f+0.22f*cos(angle*blades);\n"
    "  float2 suv=saturate(uv+taps[i]*px*polygon); float tapDepth=linearDepth(gDepth.Sample(gLinearClamp,suv));\n"
    "  float foregroundReject=(sceneZ>focusZ && tapDepth<focusZ && tapDepth<sceneZ*0.92f)?0.15f:1.0f;\n"
    "  float3 sampleColor=gScene.Sample(gLinearClamp,suv).rgb; float highlight=max(luminance(sampleColor)-gDOF3.y,0.0f)*gDOF3.x;\n"
    "  float weight=foregroundReject*(1.0f+highlight); accum+=sampleColor*weight; total+=weight; }\n"
    " return accum/max(total,0.0001f); }\n"
    "float3 applyMotionBlur(float2 uv,float3 baseColor) {\n"
    " if(gMotion0.x<0.5f || gMotion0.y<=0.0001f) return baseColor;\n"
    " float2 centered=uv-0.5f; float radius=length(centered)*2.0f; float mask=smoothstep(gMotion1.w,max(gMotion2.x,gMotion1.w+0.001f),radius);\n"
    " // ObjectScale currently scales the radial camera-zoom term; per-object velocity vectors are a later velocity-buffer feature.\n"
    " float2 velocity=gMotion2.yz*gMotion1.y + centered*gMotion2.w*gMotion1.z;\n"
    " float shutter=saturate(gMotion0.z/360.0f); velocity*=gMotion0.y*shutter*mask;\n"
    " float velocityPixels=length(velocity*float2(gScreen.w,gScreen.w/max(gScreen.z,0.0001f)));\n"
    " float limit=max(gMotion1.x,0.0f); if(velocityPixels>limit && velocityPixels>0.0001f) velocity*=limit/velocityPixels;\n"
    " if(length(velocity)<0.00001f) return baseColor; int samples=clamp((int)gMotion0.w,2,16); float3 sum=baseColor;\n"
    " [unroll] for(int i=1;i<16;++i) { if(i<samples) { float t=((float)i/(samples-1))-0.5f; sum+=gScene.Sample(gLinearClamp,saturate(uv+velocity*t)).rgb; } }\n"
    " return sum/(float)samples; }\n"
    "float3 reconstructViewPosition(float2 uv,float rawDepth) {\n"
    " float z=linearDepth(rawDepth); float x=(uv.x*2.0f-1.0f)*z/max(abs(gSSR2.y),0.0001f);\n"
    " float y=(1.0f-uv.y*2.0f)*z/max(abs(gSSR2.z),0.0001f); return float3(x,y,z); }\n"
    "float2 projectViewPosition(float3 p) { float invZ=rcp(max(p.z,0.0001f)); return float2(0.5f+(p.x*gSSR2.y*invZ)*0.5f,0.5f-(p.y*gSSR2.z*invZ)*0.5f); }\n"
    "float3 viewToWorldDirection(float3 v) { return normalize(float3(dot(v,gSSRView0.xyz),dot(v,gSSRView1.xyz),dot(v,gSSRView2.xyz))); }\n"
    "float3 sampleSSRProbe(float3 viewDirection,float roughness) {\n"
    " float3 worldDirection=viewToWorldDirection(viewDirection);\n"
    " return gSSRProbe.SampleLevel(gLinearClamp,worldDirection,saturate(roughness)*5.0f).rgb; }\n"
    "bool reconstructViewNormal(float2 uv,float3 centerPosition,out float3 normal) {\n"
    " float2 px=gScreen.xy; float2 uvR=min(uv+float2(px.x,0),float2(1.0f,1.0f));\n"
    " float2 uvL=max(uv-float2(px.x,0),float2(0.0f,0.0f));\n"
    " float2 uvD=min(uv+float2(0,px.y),float2(1.0f,1.0f));\n"
    " float2 uvU=max(uv-float2(0,px.y),float2(0.0f,0.0f));\n"
    " float rawR=gDepth.SampleLevel(gPointClamp,uvR,0).r, rawL=gDepth.SampleLevel(gPointClamp,uvL,0).r;\n"
    " float rawD=gDepth.SampleLevel(gPointClamp,uvD,0).r, rawU=gDepth.SampleLevel(gPointClamp,uvU,0).r;\n"
    " float zTolerance=max(0.025f,centerPosition.z*0.025f);\n"
    " bool validR=rawR<0.999999f, validL=rawL<0.999999f, validD=rawD<0.999999f, validU=rawU<0.999999f;\n"
    " float3 pR=validR?reconstructViewPosition(uvR,rawR):centerPosition;\n"
    " float3 pL=validL?reconstructViewPosition(uvL,rawL):centerPosition;\n"
    " float3 pD=validD?reconstructViewPosition(uvD,rawD):centerPosition;\n"
    " float3 pU=validU?reconstructViewPosition(uvU,rawU):centerPosition;\n"
    " validR=validR && abs(pR.z-centerPosition.z)<=zTolerance; validL=validL && abs(pL.z-centerPosition.z)<=zTolerance;\n"
    " validD=validD && abs(pD.z-centerPosition.z)<=zTolerance; validU=validU && abs(pU.z-centerPosition.z)<=zTolerance;\n"
    " float3 dx,dy;\n"
    " if(validR && validL) dx=(abs(pR.z-centerPosition.z)<=abs(pL.z-centerPosition.z))?(pR-centerPosition):(centerPosition-pL);\n"
    " else if(validR) dx=pR-centerPosition; else if(validL) dx=centerPosition-pL; else { normal=float3(0,0,0); return false; }\n"
    " if(validD && validU) dy=(abs(pD.z-centerPosition.z)<=abs(pU.z-centerPosition.z))?(pD-centerPosition):(centerPosition-pU);\n"
    " else if(validD) dy=pD-centerPosition; else if(validU) dy=centerPosition-pU; else { normal=float3(0,0,0); return false; }\n"
    " float3 n=cross(dx,dy); float n2=dot(n,n); if(n2<1.0e-10f) { normal=float3(0,0,0); return false; }\n"
    " normal=n*rsqrt(n2); if(dot(normal,-centerPosition)<0.0f) normal=-normal; return true; }\n"
    "float3 sampleEdgeAwareHitColor(float2 uv,float roughness,float centerDepth,float2 centerMaterial,out float edgeConfidence) {\n"
    " float2 dimensions=float2(gScreen.w,gScreen.w/max(gScreen.z,0.0001f)); float2 pixel=uv*dimensions-0.5f;\n"
    " float2 basePixel=floor(pixel); float2 fraction=frac(pixel); float tolerance=max(0.04f,centerDepth*(0.004f+roughness*0.025f));\n"
    " float3 sum=0.0f; float total=0.0f;\n"
    " [unroll] for(int y=0;y<2;++y) { [unroll] for(int x=0;x<2;++x) {\n"
    "  float2 axisWeight=float2((x==0)?(1.0f-fraction.x):fraction.x,(y==0)?(1.0f-fraction.y):fraction.y); float bilinearWeight=axisWeight.x*axisWeight.y;\n"
    "  float2 samplePixel=clamp(basePixel+float2((float)x,(float)y),float2(0.0f,0.0f),dimensions-1.0f);\n"
    "  float2 sampleUV=(samplePixel+0.5f)/dimensions; float raw=gDepth.SampleLevel(gPointClamp,sampleUV,0).r; if(raw>=0.999999f) continue;\n"
    "  float tapDepth=linearDepth(raw); float depthWeight=exp2(-abs(tapDepth-centerDepth)/tolerance*4.0f);\n"
    "  float2 tapMaterial=gMaterial.SampleLevel(gPointClamp,sampleUV,0); float materialDelta=abs(tapMaterial.x-centerMaterial.x)*5.0f+abs(tapMaterial.y-centerMaterial.y)*3.0f;\n"
    "  float weight=bilinearWeight*depthWeight*exp2(-materialDelta); if(weight>0.0005f) { sum+=gScene.SampleLevel(gPointClamp,sampleUV,0).rgb*weight; total+=weight; }\n"
    " } }\n"
    " edgeConfidence=saturate(total); return (total>0.0001f)?(sum/total):gScene.SampleLevel(gPointClamp,uv,0).rgb; }\n"
    "float3 sampleReflectionColor(float2 uv,float roughness,float centerDepth,float2 centerMaterial,out float filterConfidence) {\n"
    " float radius=min(gSSR2.x*roughness*roughness*3.0f,4.0f); float2 blurPx=gScreen.xy*radius;\n"
    " float edgeConfidence=0.0f; float3 center=sampleEdgeAwareHitColor(uv,roughness,centerDepth,centerMaterial,edgeConfidence);\n"
    " float3 sum=center; float total=1.0f; filterConfidence=lerp(0.80f,1.0f,edgeConfidence); if(radius<=0.05f) return center;\n"
    " const float2 taps[12]={float2(1,0),float2(-1,0),float2(0,1),float2(0,-1),float2(0.7071f,0.7071f),float2(-0.7071f,0.7071f),float2(0.7071f,-0.7071f),float2(-0.7071f,-0.7071f),float2(0.9239f,0.3827f),float2(-0.9239f,0.3827f),float2(0.3827f,-0.9239f),float2(-0.3827f,-0.9239f)};\n"
    " float depthTolerance=max(0.04f,centerDepth*(0.004f+roughness*0.025f)); float accepted=0.0f;\n"
    " [unroll] for(int i=0;i<12;++i) { float2 sampleUV=uv+taps[i]*blurPx; if(any(sampleUV<=0.0f) || any(sampleUV>=1.0f)) continue;\n"
    "  float raw=gDepth.SampleLevel(gPointClamp,sampleUV,0).r; if(raw>=0.999999f) continue;\n"
    "  float tapDepth=linearDepth(raw); float depthWeight=exp2(-abs(tapDepth-centerDepth)/depthTolerance*3.0f);\n"
    "  float2 tapMaterial=gMaterial.SampleLevel(gPointClamp,sampleUV,0); float materialDelta=abs(tapMaterial.x-centerMaterial.x)*5.0f+abs(tapMaterial.y-centerMaterial.y)*3.0f;\n"
    "  float materialWeight=exp2(-materialDelta); float weight=depthWeight*materialWeight;\n"
    "  if(weight>0.015f) { sum+=gScene.SampleLevel(gLinearClamp,sampleUV,0).rgb*weight; total+=weight; accepted+=weight; } }\n"
    " filterConfidence*=lerp(0.85f,1.0f,saturate(accepted/5.0f)); return sum/max(total,0.0001f); }\n"
    "float3 applySSR(float2 uv,float3 baseColor,out float4 historyColor,out float4 historyMeta) {\n"
    " historyColor=float4(0.0f,0.0f,0.0f,-1.0f); historyMeta=0.0f;\n"
    " if(gSSR0.x<0.5f || gSSR0.y<=0.0001f || gSSR0.z<=0.001f) return baseColor;\n"
    " float raw=gDepth.SampleLevel(gPointClamp,uv,0).r; if(raw>=0.999999f) return baseColor;\n"
    " float2 material=gMaterial.SampleLevel(gPointClamp,uv,0); float roughness=saturate(material.r); float metallic=saturate(material.g);\n"
    " if(roughness>=gSSR0.w) return baseColor;\n"
    " float3 position=reconstructViewPosition(uv,raw); float3 normal;\n"
    " if(!reconstructViewNormal(uv,position,normal)) return baseColor;\n"
    " float3 incident=normalize(position); float ndv=saturate(dot(normal,-incident)); if(ndv<=0.015f) return baseColor;\n"
    " float3 rayDirection=normalize(reflect(incident,normal));\n"
    " // Rays toward the camera are traced too; the near-plane check ends the ray safely.\n"
    " float thickness=max(gSSR1.z,0.001f),maxDistance=max(gSSR0.z,0.1f);\n"
    " float rayBias=max(gSSR3.z,position.z*gSSR3.z*0.02f); float3 rayOrigin=position+normal*rayBias;\n"
    " float3 rayEnd=rayOrigin+rayDirection*maxDistance; float2 endUV=projectViewPosition(rayEnd);\n"
    " float2 pixelDelta=(endUV-uv)*float2(gScreen.w,gScreen.w/max(gScreen.z,0.0001f));\n"
    " int userSteps=clamp((int)gSSR1.x,4,96); int adaptiveSteps=(int)ceil(length(pixelDelta)*0.9f);\n"
    " int steps=clamp(max(userSteps,adaptiveSteps),4,128); int refineSteps=clamp((int)gSSR1.y,0,12);\n"
    " float previousT=0.0f,previousDelta=0.0f,hitT=-1.0f,hitFacing=0.0f; float2 hitUV=uv; bool leftScreen=false; bool havePreviousDepthSample=false;\n"
    " [loop] for(int step=1;step<=128;++step) { if(step>steps) break; float t=maxDistance*((float)step/(float)steps);\n"
    "  float3 rayPoint=rayOrigin+rayDirection*t; if(rayPoint.z<=0.001f) { leftScreen=true; break; }\n"
    "  float2 sampleUV=projectViewPosition(rayPoint); if(any(sampleUV<=0.001f) || any(sampleUV>=0.999f)) { leftScreen=true; break; }\n"
    "  float sampleRaw=gDepth.SampleLevel(gPointClamp,sampleUV,0).r;\n"
    "  if(sampleRaw<0.999999f) { float surfaceZ=linearDepth(sampleRaw); float delta=rayPoint.z-surfaceZ;\n"
    "   if(!havePreviousDepthSample) { previousDelta=delta; previousT=t; havePreviousDepthSample=true; continue; }\n"
    "   if(previousDelta<0.0f && delta>=0.0f) {\n"
    "    float lowT=previousT,highT=t,lowDelta=previousDelta,highDelta=delta;\n"
    "    [loop] for(int refine=0;refine<12;++refine) { if(refine>=refineSteps) break; float midT=(lowT+highT)*0.5f;\n"
    "     float3 midPoint=rayOrigin+rayDirection*midT; float2 midUV=projectViewPosition(midPoint);\n"
    "     if(any(midUV<=0.001f) || any(midUV>=0.999f)) { lowT=midT; continue; }\n"
    "     float midRaw=gDepth.SampleLevel(gPointClamp,midUV,0).r;\n"
    "     if(midRaw>=0.999999f) { lowT=midT; continue; }\n"
    "     float midDelta=midPoint.z-linearDepth(midRaw); if(midDelta>=0.0f) { highT=midT; highDelta=midDelta; } else { lowT=midT; lowDelta=midDelta; } }\n"
    "    float bracket=max(highT-lowT,0.000001f); float denominator=highDelta-lowDelta;\n"
    "    float secantT=(abs(denominator)>0.000001f)?(lowT+(-lowDelta/denominator)*bracket):(lowT+highT)*0.5f;\n"
    "    float refinedT=clamp(secantT,lowT+bracket*0.1f,highT-bracket*0.1f); float3 refinedPoint=rayOrigin+rayDirection*refinedT;\n"
    "    float2 refinedUV=projectViewPosition(refinedPoint); float refinedRaw=gDepth.SampleLevel(gPointClamp,refinedUV,0).r;\n"
    "    if(refinedRaw<0.999999f) { float refinedDepth=linearDepth(refinedRaw); float deltaDepth=refinedPoint.z-refinedDepth;\n"
    "     float finalTolerance=max(thickness*1.25f,refinedDepth*0.002f);\n"
    "     float3 targetPosition=reconstructViewPosition(refinedUV,refinedRaw); float3 targetNormal;\n"
    "     if(abs(deltaDepth)<=finalTolerance && reconstructViewNormal(refinedUV,targetPosition,targetNormal)) {\n"
    "      hitFacing=saturate(dot(targetNormal,-rayDirection)); if(hitFacing>0.025f) { hitT=refinedT; hitUV=refinedUV; break; } } }\n"
    "   }\n"
    "   previousDelta=delta; previousT=t; havePreviousDepthSample=true;\n"
    "  } else { previousDelta=0.0f; previousT=t; havePreviousDepthSample=false; }\n"
    " }\n"
    " float3 f0=lerp(float3(0.04f,0.04f,0.04f),baseColor,metallic);\n"
    " float fresnel=pow(1.0f-ndv,5.0f); float3 reflectivity=f0+(1.0f-f0)*fresnel;\n"
    " float confidence=1.0f-saturate(roughness/max(gSSR0.w,0.0001f));\n"
    " float3 probeColor=0.0f; if(gSSR2.w>0.5f) probeColor=sampleSSRProbe(rayDirection,roughness);\n"
    " if(hitT<0.0f) { if(gSSR2.w>0.5f) { float probeConfidence=leftScreen?0.9f:0.65f; float amount=gSSR0.y*confidence*probeConfidence;\n"
    "   return lerp(baseColor,probeColor,saturate(amount)*reflectivity); } return baseColor; }\n"
    " float2 edgeDistance=min(hitUV,1.0f-hitUV); float edge=min(edgeDistance.x,edgeDistance.y);\n"
    " float edgeFade=(gSSR1.w<=0.0001f)?1.0f:smoothstep(0.0f,gSSR1.w,edge);\n"
    " float distanceFade=1.0f-smoothstep(maxDistance*0.55f,maxDistance,hitT);\n"
    " float facingFade=smoothstep(0.025f,0.25f,hitFacing); float screenConfidence=saturate(edgeFade*distanceFade*facingFade);\n"
    " float hitRaw=gDepth.SampleLevel(gPointClamp,hitUV,0).r; float hitDepth=linearDepth(hitRaw);\n"
    " float2 hitMaterial=gMaterial.SampleLevel(gPointClamp,hitUV,0); float filterConfidence=1.0f;\n"
    " float3 reflected=sampleReflectionColor(hitUV,roughness,hitDepth,hitMaterial,filterConfidence);\n"
    " if(gSSR2.w>0.5f) reflected=lerp(probeColor,reflected,screenConfidence);\n"
    " screenConfidence*=filterConfidence; float3 currentReflection=reflected;\n"
    " if(gSSR3.x>0.5f) { float4 previousHistory=gSSRHistory.SampleLevel(gPointClamp,uv,0); float4 previousMeta=gSSRHistoryMeta.SampleLevel(gPointClamp,uv,0);\n"
    "  float3 previousNormal=normalize(previousMeta.rgb*2.0f-1.0f); float depthTolerance=max(0.04f,position.z*0.0125f);\n"
    "  bool depthMatch=previousHistory.a>0.0f && abs(previousHistory.a-position.z)<=depthTolerance;\n"
    "  bool normalMatch=dot(previousNormal,normal)>0.90f; bool roughnessMatch=abs(previousMeta.a-roughness)<0.12f;\n"
    "  if(depthMatch && normalMatch && roughnessMatch) { float historyWeight=min(gSSR3.y,0.92f)*screenConfidence;\n"
    "   reflected=lerp(currentReflection,previousHistory.rgb,saturate(historyWeight)); } }\n"
    " historyColor=float4(reflected,max(position.z,0.001f)); historyMeta=float4(normal*0.5f+0.5f,roughness);\n"
    " float reflectionConfidence=(gSSR2.w>0.5f)?max(screenConfidence,0.35f):screenConfidence;\n"
    " return lerp(baseColor,reflected,saturate(gSSR0.y*confidence*reflectionConfidence)*reflectivity); }\n"
    "struct CompositeOutput { float4 color : SV_TARGET0; float4 ssrHistory : SV_TARGET1; float4 ssrMetadata : SV_TARGET2; };\n"
    "float4 GodRaysPS(VSOutput input) : SV_TARGET {\n"
    " if(gGodRays0.x<0.5f || gGodRays2.z<0.5f || gGodRays0.w<=0.0001f) return float4(0.0f,0.0f,0.0f,1.0f);\n"
    " float2 uv=input.uv; float2 sourceUV=saturate(gGodRays1.zw); int sampleCount=clamp((int)gGodRays2.y,4,80);\n"
    " float2 stepUV=(uv-sourceUV)*(min(gGodRays0.w,2.0f)/(float)sampleCount); float2 sampleUV=sourceUV;\n"
    " float accumulated=0.0f; float illuminationDecay=1.0f; int marchedSamples=0;\n"
    " float2 sunTexel=gScreen.xy*8.0f; float sourceEnergy=0.0f;\n"
    " float3 sourceCenter=gScene.SampleLevel(gLinearClamp,sourceUV,0).rgb;\n"
    " float3 sourceBloom=gBloom.SampleLevel(gLinearClamp,sourceUV,0).rgb;\n"
    " sourceEnergy=max(sourceEnergy,max(saturate((luminance(sourceCenter)-0.10f)*1.8f),saturate(luminance(sourceBloom)*2.5f)));\n"
    " float3 sourceLeft=gScene.SampleLevel(gLinearClamp,saturate(sourceUV-float2(sunTexel.x,0)),0).rgb;\n"
    " float3 sourceRight=gScene.SampleLevel(gLinearClamp,saturate(sourceUV+float2(sunTexel.x,0)),0).rgb;\n"
    " float3 sourceUp=gScene.SampleLevel(gLinearClamp,saturate(sourceUV-float2(0,sunTexel.y)),0).rgb;\n"
    " float3 sourceDown=gScene.SampleLevel(gLinearClamp,saturate(sourceUV+float2(0,sunTexel.y)),0).rgb;\n"
    " sourceEnergy=max(sourceEnergy,max(max(saturate((luminance(sourceLeft)-0.10f)*1.8f),saturate((luminance(sourceRight)-0.10f)*1.8f)),max(saturate((luminance(sourceUp)-0.10f)*1.8f),saturate((luminance(sourceDown)-0.10f)*1.8f))));\n"
    " sourceEnergy=max(sourceEnergy,0.025f);\n"
    " [loop] for(int i=0;i<sampleCount;++i) {\n"
    "  if(any(sampleUV<0.0f) || any(sampleUV>1.0f)) break;\n"
    "  float rawDepth=gDepth.SampleLevel(gPointClamp,sampleUV,0).r;\n"
    "  float skyVisibility=smoothstep(0.9998f,0.99999f,rawDepth);\n"
    "  float3 sceneSample=gScene.SampleLevel(gLinearClamp,sampleUV,0).rgb;\n"
    "  float3 bloomSample=gBloom.SampleLevel(gLinearClamp,sampleUV,0).rgb;\n"
    "  float sceneLuma=luminance(sceneSample); float bloomLuma=luminance(bloomSample);\n"
    "  float sceneHighlight=smoothstep(0.38f,1.45f,sceneLuma);\n"
    "  float bloomHighlight=(gBloom0.x>0.0001f)?smoothstep(0.008f,0.16f,bloomLuma):0.0f;\n"
    "  float visibleSource=max(sceneHighlight,bloomHighlight);\n"
    "  float rayVisibility=max(visibleSource*0.75f,skyVisibility*sourceEnergy*0.38f);\n"
    "  accumulated+=rayVisibility*illuminationDecay; marchedSamples++; illuminationDecay*=saturate(gGodRays1.x);\n"
    "  sampleUV+=stepUV;\n"
    " }\n"
    " float rayAverage=accumulated/(float)max(marchedSamples,1);\n"
    " float rayStrength=rayAverage*gGodRays0.y*gGodRays0.z*gGodRays1.y*7.25f*sourceEnergy;\n"
    " float rawTargetDepth=gDepth.SampleLevel(gPointClamp,uv,0).r;\n"
    " float targetSky=smoothstep(0.9998f,0.99999f,rawTargetDepth);\n"
    " float targetVisibility=lerp(0.12f,1.0f,targetSky);\n"
    " float3 rays=float3(1.0f,0.84f,0.64f)*(rayStrength*targetVisibility);\n"
    " if(gGodRays2.w>0.5f) { float3 previous=gGodRaysHistory.SampleLevel(gLinearClamp,input.uv,0).rgb;\n"
    "  rays=lerp(rays,previous,saturate(gGodRays3.x)); }\n"
    " return float4(max(rays,0.0f),1.0f); }\n"
    "CompositeOutput CompositePS(VSOutput input) {\n"
    " float2 uv=input.uv; float2 centered=uv-0.5f; float radius=length(centered);\n"
    " float caEdge=saturate((radius-gCA0.y)/max(1.0f-gCA0.y,0.0001f));\n"
    " float caStrength=gCA0.x*pow(caEdge,max(gCA0.z,0.1f));\n"
    " float2 radialPixels=centered*float2(gScreen.w,gScreen.w/max(gScreen.z,0.0001f));\n"
    " float2 caDir=(gCA1.x<0.5f)?normalize(radialPixels+float2(0.000001f,0.000001f)):float2(cos(gCA0.w),sin(gCA0.w));\n"
    " float2 caOffset=caDir*caStrength*gScreen.xy; int taps=clamp((int)gCA1.y,1,8);\n"
    " float3 sourceColor=gScene.Sample(gLinearClamp,uv).rgb; float3 color; float4 ssrHistory=float4(0.0f,0.0f,0.0f,-1.0f); float4 ssrMetadata=0.0f;\n"
    " if(caStrength>0.0001f) { float3 accum=0.0f; [unroll] for(int i=0;i<8;++i) { if(i<taps) { float t=(float)(i+1)/taps;\n"
    "  float2 ur=saturate(uv+caOffset*gCA1.z*t); float2 ug=saturate(uv+caOffset*gCA1.w*t); float2 ub=saturate(uv-caOffset*gCA2.x*t);\n"
    "  float3 cr=gScene.Sample(gLinearClamp,ur).rgb; float3 cg=gScene.Sample(gLinearClamp,ug).rgb; float3 cb=gScene.Sample(gLinearClamp,ub).rgb;\n"
    "  accum+=float3(cr.r,cg.g,cb.b); } } float3 shifted=accum/(float)taps;\n"
    "  float2 extent=abs(caOffset)*float2(max(gCA1.z,gCA1.w),gCA2.x); float2 edge=min(uv,1.0f-uv);\n"
    "  float edgeFade=min(saturate(edge.x/max(extent.x,0.000001f)),saturate(edge.y/max(extent.y,0.000001f)));\n"
    "  color=lerp(sourceColor,shifted,edgeFade); }\n"
    " else color=sourceColor;\n"
    " color=applySSR(uv,color,ssrHistory,ssrMetadata);\n"
    " color=applyMotionBlur(uv,color);\n"
    " color=applyDOF(uv,color);\n"
    " color=applyFXAA(uv,color);\n"
    " if(gBloom0.x>0.0001f) { float3 glow=gBloom.Sample(gLinearClamp,uv).rgb*gBloomTintClamp.rgb;\n"
    "  if(gBloomExtra.y>0.0001f && gBloomExtra.z>0.5f) { float3 dirt=gDirt.Sample(gLinearClamp,uv).rgb; glow*=lerp(float3(1.0f,1.0f,1.0f),dirt,saturate(gBloomExtra.y)); }\n"
    "  color+=glow*gBloom0.x; }\n"
    " if(gGodRays0.x>0.5f && gGodRays2.z>0.5f) { float2 haloStep=gScreen.xy*3.0f;\n"
    "  float3 rays=gGodRays.Sample(gLinearClamp,uv).rgb;\n"
    "  float3 rayHalo=(gGodRays.Sample(gLinearClamp,saturate(uv+float2(haloStep.x,0))).rgb+gGodRays.Sample(gLinearClamp,saturate(uv-float2(haloStep.x,0))).rgb+\n"
    "   gGodRays.Sample(gLinearClamp,saturate(uv+float2(0,haloStep.y))).rgb+gGodRays.Sample(gLinearClamp,saturate(uv-float2(0,haloStep.y))).rgb)*0.25f;\n"
    "  color+=rays+rayHalo*(0.16f+gBloom0.x*0.08f); }\n"
    " if(gHdr0.x>0.0001f) { color=max(color,0.0f)*gHdr0.x; color=(color-gHdr0.z)*gHdr0.y+gHdr0.z;\n"
    "  if(gHdr2.x>0.5f) { color=acesToneMap(max(color,0.0f)); float3 whiteMapped=acesToneMap(float3(gHdr0.w,gHdr0.w,gHdr0.w)); float white=max(whiteMapped.r,0.0001f); color=saturate(color/white); }\n"
    "  else color=color/(1.0f+max(color,0.0f));\n"
    "  color=lerp(color,color/(1.0f+max(color-0.5f,0.0f)*gHdr1.x),saturate(gHdr1.x));\n"
    "  color=lerp(color,pow(saturate(color),1.0f+max(gHdr1.y,0.0f)),saturate(gHdr1.y));\n"
    "  color*=gHdrWhiteBalance.rgb*gHdrTint.rgb; float lum=luminance(color);\n"
    "  float saturation=clamp(gHdr1.z+gHdr1.w*(1.0f-saturate(max(color.r,max(color.g,color.b))-min(color.r,min(color.g,color.b)))),0.0f,3.0f);\n"
    "  color=lerp(lum.xxx,color,saturation); }\n"
    " if(gVignette0.x>0.0001f) { float2 vp=uv-gVignette1.xy; vp.x*=lerp(1.0f,gScreen.z,saturate(gVignette0.w));\n"
    "  float edge=smoothstep(gVignette0.y,gVignette0.y+max(gVignette0.z,0.0001f),length(vp));\n"
    "  edge=pow(saturate(edge),max(gVignette1.w,0.1f));\n"
    "  float amount=saturate(gVignette0.x*edge); color=lerp(color,gVignetteColor.rgb,amount);\n"
    "  float lum=luminance(color); color=lerp(color,lum.xxx,saturate(gVignette1.z*edge)); }\n"
    " float4 overlay=gOverlay.Sample(gLinearClamp,uv); if(overlay.a>0.0001f) color=color*(1.0f-saturate(overlay.a))+overlay.rgb;\n"
    " CompositeOutput output; output.color=float4(saturate(color),1.0f); output.ssrHistory=ssrHistory; output.ssrMetadata=ssrMetadata; return output; }\n";

struct gxDX12PostFXConstants{
    FLOAT hdr0[4];             // exposure, contrast, pivot, white point
    FLOAT hdr1[4];             // shoulder, toe, saturation, vibrance
    FLOAT hdr2[4];             // ACES filmic enable
    FLOAT hdrWhiteBalance[4];  // RGB multipliers
    FLOAT hdrTint[4];          // RGB tint multipliers
    FLOAT bloom0[4];           // intensity, threshold, soft knee, radius
    FLOAT bloomTintClamp[4];   // RGB tint, brightness clamp
    FLOAT bloomExtra[4];       // anamorphic stretch, procedural dirt intensity
    FLOAT vignette0[4];        // intensity, radius, feather, roundness/aspect lock
    FLOAT vignette1[4];        // center X/Y, edge desaturation
    FLOAT vignetteColor[4];    // RGB vignette tint
    FLOAT chromatic0[4];       // pixel intensity, start radius, falloff, direction angle radians
    FLOAT chromatic1[4];       // mode, taps, red weight, green weight
    FLOAT chromatic2[4];       // blue weight
    FLOAT fxaa[4];             // enabled, subpixel, edge threshold, edge threshold min
    FLOAT screen[4];           // inverse width, inverse height, aspect, width
    FLOAT dof0[4];              // enabled, intensity, focus distance, f-stop
    FLOAT dof1[4];              // autofocus enabled, focus X/Y, response
    FLOAT dof2[4];              // blur amount, max pixels, near scale, far scale
    FLOAT dof3[4];              // highlight boost/threshold, blade count, anamorphic
    FLOAT depthParams[4];       // projection B/A, near, far for linear depth
    FLOAT motion0[4];           // enabled, intensity, shutter degrees, sample count
    FLOAT motion1[4];           // max velocity, camera scale, radial-motion scale, center inner
    FLOAT motion2[4];           // center outer, camera screen velocity X/Y, zoom velocity
    FLOAT ssr0[4];              // enabled, intensity, max distance, actual material roughness cutoff
    FLOAT ssr1[4];              // ray steps, refinement steps, thickness, edge fade
    FLOAT ssr2[4];              // blur pixels, projection scale X, projection scale Y, probe enabled
    FLOAT ssrView0[4];          // camera view rotation row 0 for world-space probe lookup
    FLOAT ssrView1[4];          // camera view rotation row 1
    FLOAT ssrView2[4];          // camera view rotation row 2
    FLOAT ssr3[4];              // temporal history valid, history blend weight, reserved
    FLOAT godRays0[4];         // enabled, intensity, exposure, density
    FLOAT godRays1[4];         // decay, weight, source X, source Y
    FLOAT godRays2[4];         // resolution scale, sample count, source valid, history valid
    FLOAT godRays3[4];         // history blend, manual source, quality preset, reserved
};
static_assert(sizeof(gxDX12PostFXConstants)==35*4*sizeof(FLOAT), "DX12 post-FX constant layout changed");

static unsigned short gxDX12FloatToHalf(float value){
    union{ float f; unsigned int u; } bits;
    bits.f=value;
    const unsigned int sign=(bits.u>>16)&0x8000u;
    int exponent=(int)((bits.u>>23)&0xffu)-127+15;
    unsigned int mantissa=bits.u&0x7fffffu;
    if(exponent<=0){
        if(exponent<-10) return (unsigned short)sign;
        mantissa=(mantissa|0x800000u)>>(1-exponent);
        if(mantissa&0x1000u) mantissa+=0x2000u;
        return (unsigned short)(sign|(mantissa>>13));
    }
    if(exponent>=31){
        if(((bits.u>>23)&0xffu)==0xffu && mantissa) return (unsigned short)(sign|0x7e00u);
        return (unsigned short)(sign|0x7bffu);
    }
    if(mantissa&0x1000u){
        mantissa+=0x2000u;
        if(mantissa&0x800000u){ mantissa=0; ++exponent; if(exponent>=31) return (unsigned short)(sign|0x7bffu); }
    }
    return (unsigned short)(sign|((unsigned int)exponent<<10)|(mantissa>>13));
}

static float gxDX12HalfToFloat(unsigned short value){
    const unsigned int sign=((unsigned int)value&0x8000u)<<16;
    unsigned int exponent=((unsigned int)value>>10)&0x1fu;
    unsigned int mantissa=(unsigned int)value&0x3ffu;
    unsigned int result=0;
    if(exponent==0){
        if(mantissa==0) result=sign;
        else{
            int shift=0;
            while((mantissa&0x400u)==0){ mantissa<<=1; ++shift; }
            mantissa&=0x3ffu;
            result=sign|((unsigned int)(127-14-shift)<<23)|(mantissa<<13);
        }
    }else if(exponent==31){ result=sign|0x7f800000u|(mantissa<<13); }
    else result=sign|((exponent+112u)<<23)|(mantissa<<13);
    union{ unsigned int u; float f; } bits;
    bits.u=result;
    return bits.f;
}

void gxDX12MatrixIdentity(FLOAT matrix[4][4]){
    memset(matrix, 0, sizeof(FLOAT) * 16);
    matrix[0][0] = 1.0f;
    matrix[1][1] = 1.0f;
    matrix[2][2] = 1.0f;
    matrix[3][3] = 1.0f;
}

void gxDX12MatrixMultiply(const FLOAT left[4][4], const FLOAT right[4][4], FLOAT output[4][4]){
    FLOAT result[4][4];
    for(int row=0; row<4; ++row){
        for(int column=0; column<4; ++column){
            result[row][column] = 0.0f;
            for(int index=0; index<4; ++index)
                result[row][column] += left[row][index] * right[index][column];
        }
    }
    memcpy(output, result, sizeof(result));
}

bool gxDX12InvertMatrix(const FLOAT input[4][4],FLOAT output[4][4]){
    FLOAT augmented[4][8];
    for(int row=0;row<4;++row){
        for(int column=0;column<4;++column) augmented[row][column]=input[row][column];
        for(int column=0;column<4;++column) augmented[row][column+4]=(row==column)?1.0f:0.0f;
    }
    for(int column=0;column<4;++column){
        int pivot=column;
        for(int row=column+1;row<4;++row)
            if(fabsf(augmented[row][column])>fabsf(augmented[pivot][column])) pivot=row;
        if(fabsf(augmented[pivot][column])<1.0e-8f) return false;
        if(pivot!=column) for(int k=0;k<8;++k){ FLOAT value=augmented[pivot][k]; augmented[pivot][k]=augmented[column][k]; augmented[column][k]=value; }
        const FLOAT inversePivot=1.0f/augmented[column][column];
        for(int k=0;k<8;++k) augmented[column][k]*=inversePivot;
        for(int row=0;row<4;++row) if(row!=column){
            const FLOAT factor=augmented[row][column];
            for(int k=0;k<8;++k) augmented[row][k]-=factor*augmented[column][k];
        }
    }
    for(int row=0;row<4;++row) for(int column=0;column<4;++column) output[row][column]=augmented[row][column+4];
    return true;
}

void gxDX12BuildNormalMatrix(const FLOAT world[4][4],FLOAT output[12]){
    const FLOAT a=world[0][0], b=world[0][1], c=world[0][2];
    const FLOAT d=world[1][0], e=world[1][1], f=world[1][2];
    const FLOAT g=world[2][0], h=world[2][1], i=world[2][2];
    const FLOAT determinant=a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
    memset(output,0,sizeof(FLOAT)*12);
    if(fabsf(determinant)<1.0e-8f){
        output[0]=output[5]=output[10]=1.0f;
        return;
    }
    const FLOAT inverseDeterminant=1.0f/determinant;
    FLOAT inverse[3][3];
    inverse[0][0]=(e*i-f*h)*inverseDeterminant;
    inverse[0][1]=(c*h-b*i)*inverseDeterminant;
    inverse[0][2]=(b*f-c*e)*inverseDeterminant;
    inverse[1][0]=(f*g-d*i)*inverseDeterminant;
    inverse[1][1]=(a*i-c*g)*inverseDeterminant;
    inverse[1][2]=(c*d-a*f)*inverseDeterminant;
    inverse[2][0]=(d*h-e*g)*inverseDeterminant;
    inverse[2][1]=(b*g-a*h)*inverseDeterminant;
    inverse[2][2]=(a*e-b*d)*inverseDeterminant;
    // Row-vector normal transformation is inverse-transpose of the supplied matrix. (Stage 13 supplies world-view.)
    for(int row=0;row<3;++row)
        for(int column=0;column<3;++column)
            output[row*4+column]=inverse[column][row];
}

std::string gxDX12ResultText(const char *operation, HRESULT result){
    char code[32];
    sprintf_s(code, sizeof(code), "0x%08lX", (unsigned long)result);
    return std::string(operation) + " failed (HRESULT " + code + ")";
}

bool gxDX12IsDeviceLostResult(HRESULT result){
    return result == DXGI_ERROR_DEVICE_REMOVED ||
           result == DXGI_ERROR_DEVICE_RESET ||
           result == DXGI_ERROR_DEVICE_HUNG;
}

}

// Per-draw upload resources are retained until the frame fence has completed.
// This avoids releasing an ID3D12Resource while the GPU may still read it.
class gxRendererDX12MeshBuffers{
public:
    ComPtr<ID3D12Resource> vertexBuffer;
    ComPtr<ID3D12Resource> indexBuffer;
    ComPtr<ID3D12Resource> constantsBuffer;
    D3D12_VERTEX_BUFFER_VIEW vertexView;
    D3D12_INDEX_BUFFER_VIEW indexView;
    UINT vertexCount;
    UINT indexCount;
    unsigned long long sourceMeshId;
    unsigned long sourceMeshRevision;

    gxRendererDX12MeshBuffers():vertexCount(0),indexCount(0),sourceMeshId(0),sourceMeshRevision(0){
        memset(&vertexView,0,sizeof(vertexView));
        memset(&indexView,0,sizeof(indexView));
    }
};

struct gxDX12TextureFrame{
    ComPtr<ID3D12Resource> resource;
    int modification;
    int width;
    int height;
    int flags;
    int cubeMode;
    UINT mipLevels;
    bool usedThisFrame;
    gxDX12TextureFrame():modification(-1),width(0),height(0),flags(0),cubeMode(0),mipLevels(1),usedThisFrame(false){}
};

struct gxDX12TextureEntry{
    UINT descriptorIndex[GX_DX12_FRAME_COUNT][2]; // 2D view, cube view
    gxDX12TextureFrame frames[GX_DX12_FRAME_COUNT];
    gxDX12TextureEntry(){ memset(descriptorIndex,0,sizeof(descriptorIndex)); }
};

struct gxDX12TransientTextureEntry{
    unsigned long long canvasId;
    int modification;
    int width;
    int height;
    int flags;
    UINT descriptorIndex;
    gxDX12TransientTextureEntry():canvasId(0),modification(-1),width(0),height(0),flags(0),descriptorIndex(0){}
};

struct gxDX12CanvasRenderTarget{
    ComPtr<ID3D12Resource> color;
    ComPtr<ID3D12Resource> depth;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D12DescriptorHeap> dsvHeap;
    UINT srvDescriptor;
    UINT width;
    UINT height;
    int canvasModification;
    D3D12_RESOURCE_STATES colorState;
    bool depthInitialized;
    bool pendingRelease;
    gxDX12CanvasRenderTarget():srvDescriptor(0),width(0),height(0),canvasModification(-1),
        colorState(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),depthInitialized(false),pendingRelease(false){}
};

struct gxDX12FrameUploadArena{
    ComPtr<ID3D12Resource> resource;
    unsigned char *mapped;
    UINT64 capacity;
    UINT64 cursor;
    gxDX12FrameUploadArena():mapped(0),capacity(0),cursor(0){}
};

struct gxDX12MipLevel{
    UINT width;
    UINT height;
    std::vector<unsigned char> pixels;
};

void gxDX12BuildMipChain(const unsigned char *base,UINT width,UINT height,bool generate,
                         std::vector<gxDX12MipLevel> &levels){
    levels.clear();
    if(!base || !width || !height) return;
    gxDX12MipLevel first;
    first.width=width; first.height=height;
    first.pixels.assign(base,base+(size_t)width*(size_t)height*4u);
    levels.push_back(first);
    while(generate && (width>1 || height>1)){
        const gxDX12MipLevel &previous=levels.back();
        gxDX12MipLevel next;
        next.width=width>1 ? width/2 : 1;
        next.height=height>1 ? height/2 : 1;
        next.pixels.resize((size_t)next.width*(size_t)next.height*4u);
        for(UINT y=0;y<next.height;++y){
            const UINT y0=(y*height)/next.height;
            const UINT y1=((y+1)*height)/next.height;
            for(UINT x=0;x<next.width;++x){
                const UINT x0=(x*width)/next.width;
                const UINT x1=((x+1)*width)/next.width;
                const UINT sampleCount=(x1-x0)*(y1-y0);
                const size_t destination=((size_t)y*next.width+x)*4u;
                for(int channel=0;channel<4;++channel){
                    unsigned sum=0;
                    for(UINT sy=y0;sy<y1;++sy){
                        for(UINT sx=x0;sx<x1;++sx){
                            const size_t source=((size_t)sy*width+sx)*4u+(size_t)channel;
                            sum+=previous.pixels[source];
                        }
                    }
                    next.pixels[destination+channel]=(unsigned char)((sum+sampleCount/2u)/sampleCount);
                }
            }
        }
        width=next.width; height=next.height;
        levels.push_back(next);
    }
}

struct gxDX12ProfilerFrameStats{
    double meshDrawCpuMs;
    double draw2DCpuMs;
    double postFXCpuMs;
    UINT64 meshDrawCalls;
    UINT64 draw2DDrawCalls;
    UINT64 triangles;
    UINT64 vertices2D;
    UINT64 resourceBarriers;
    UINT64 pipelineBinds;
    UINT64 pipelineCacheSkips;
    UINT64 meshCacheHits;
    UINT64 meshCacheMisses;
    UINT64 textureCacheHits;
    UINT64 textureCacheMisses;
    UINT64 descriptorWrites;
    UINT64 uploadAllocations;
    UINT64 uploadBytes;
    UINT64 constantBufferBytes;
    gxDX12ProfilerFrameStats(){ memset(this,0,sizeof(*this)); }
};

struct gxRendererDX12Impl{
    HWND window;
    UINT width;
    UINT height;
    gxRendererCreateInfo createInfo;
    UINT frameIndex;
    UINT rtvDescriptorSize;
    UINT64 nextFenceValue;
    UINT64 frameFenceValues[GX_DX12_FRAME_COUNT];
    HANDLE fenceEvent;

    bool initialized;
    bool suspended;
    bool deviceLost;
    bool hardwareAcceleration;
    bool drawTestPattern;
    bool frameOpen;
    bool frameSubmitted;
    bool pendingResize;
    int pendingWidth;
    int pendingHeight;
    D3D12_VIEWPORT activeViewport;
    D3D12_RECT activeScissor;
    D3D12_VIEWPORT savedDisplayViewport;
    D3D12_RECT savedDisplayScissor;
    D3D12_VIEWPORT savedOverlayViewport;
    D3D12_RECT savedOverlayScissor;
    unsigned long long activeRenderTargetId;
    gxCanvas *activeRenderTargetCanvas;
    UINT activeRenderWidth;
    UINT activeRenderHeight;
    bool graphicsBindingsInitialized;
    UINT boundTexture2D[8];
    UINT boundTextureCube[8];
    ID3D12PipelineState *boundPipelineState;

    FLOAT ambientColor[3];
    FLOAT materialColor[4];
    FLOAT materialShininess;
    // Per-draw material values used by the SSR material attachment.
    FLOAT materialRoughness;
    FLOAT materialMetallic;
    gxDX12Light lights[8];
    UINT lightCount;
    FLOAT fogColor[3];
    FLOAT fogStart,fogEnd,fogDensity;
    int fogMode;
    gxDX12TextureStage activeTextureStages[8];
    int activeTextureStageCount;
    int activeRenderFeatures;
    int activeBlendMode;
    bool alphaTestEnabled;
    FLOAT alphaReference;
    int activeDepthMode;
    std::vector<gxDX12QueuedDraw> queuedSceneDraws;
    bool shadowPassActive;
    UINT shadowCascadeIndex;
    bool shadowEnabled;
    FLOAT shadowStrength,shadowDistance,shadowCascadeLambda,shadowBias,shadowPCFRadius;
    UINT shadowResolution;
    ComPtr<ID3D12Resource> shadowMap;
    ComPtr<ID3D12PipelineState> shadowPipelineState;
    D3D12_RESOURCE_STATES shadowMapState;
    FLOAT shadowViewProjection[3][4][4];
    FLOAT shadowCascadeSplits[4];
    UINT srvDescriptorSize;
    UINT nextTextureDescriptor;
    UINT transientTextureDescriptorCursor[GX_DX12_FRAME_COUNT];

    // Main swapchain scene and post-FX history are frame-local RGBA targets.
    // Bloom remains half-resolution; SSR history stays full-resolution for stable reprojection.
    ComPtr<ID3D12Resource> hdrSceneTargets[GX_DX12_FRAME_COUNT];
    ComPtr<ID3D12Resource> bloomTargets[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES hdrSceneStates[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES bloomStates[GX_DX12_FRAME_COUNT];
    ComPtr<ID3D12Resource> overlayTargets[GX_DX12_FRAME_COUNT];
    ComPtr<ID3D12Resource> ssrMaterialTargets[GX_DX12_FRAME_COUNT];
    ComPtr<ID3D12Resource> ssrHistoryTargets[GX_DX12_FRAME_COUNT];
    ComPtr<ID3D12Resource> ssrHistoryMetaTargets[GX_DX12_FRAME_COUNT];
    ComPtr<ID3D12Resource> godRaysTargets[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES overlayStates[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES ssrMaterialStates[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES ssrHistoryStates[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES ssrHistoryMetaStates[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES godRaysStates[GX_DX12_FRAME_COUNT];
    bool ssrHistoryValid[GX_DX12_FRAME_COUNT];
    bool godRaysHistoryValid[GX_DX12_FRAME_COUNT];
    D3D12_RESOURCE_STATES depthState;
    bool overlayActive;
    bool overlayPrepared;
    bool postFXInclude2D;
    bool cameraViewCaptured;
    bool havePreviousCameraView;
    FLOAT previousCameraView[4][4];
    FLOAT currentCameraView[4][4];
    FLOAT currentCameraProjection[4][4];
    FLOAT previousGodRaysSourceX,previousGodRaysSourceY;
    FLOAT previousGodRaysResolutionScale;
    bool godRaysSourceCaptured;
    FLOAT previousSSRProjectionScaleX,previousSSRProjectionScaleY;
    FLOAT cameraMotionX,cameraMotionY,cameraZoomMotion;
    bool postFXEnabled;
    // True only while this frame's main HDR scene writes the SSR material MRT.
    // SSR-off frames use a single-target HDR PSO and do not touch this buffer.
    bool ssrMaterialWriteActive;
    gxDX12PostFXConstants postFXSettings;
    gxCanvas *postFXDirtTexture;
    gxCanvas *postFXSSRProbeTexture;

    std::string lastError;

    // GPU profiling uses timestamp queries resolved into a persistently mapped
    // READBACK buffer. Results are consumed only after the frame-slot fence has
    // completed, so profiling never adds a CPU/GPU synchronization stall.
    ComPtr<ID3D12QueryHeap> profilerQueryHeap;
    ComPtr<ID3D12Resource> profilerReadbackBuffer;
    UINT64 *profilerReadbackMapped;
    UINT64 profilerTimestampFrequency;
    bool profilerAvailable;
    bool profilerFramePending[GX_DX12_FRAME_COUNT];
    LARGE_INTEGER profilerQpcFrequency;
    LARGE_INTEGER profilerFrameStart[GX_DX12_FRAME_COUNT];
    double profilerFenceWaitMs[GX_DX12_FRAME_COUNT];
    double profilerCpuBuildMs[GX_DX12_FRAME_COUNT];
    double profilerPresentMs[GX_DX12_FRAME_COUNT];
    bool profilerGodRaysEnabled[GX_DX12_FRAME_COUNT];
    bool profilerBloomEnabled[GX_DX12_FRAME_COUNT];
    FLOAT profilerRayResolution[GX_DX12_FRAME_COUNT];
    UINT profilerRaySamples[GX_DX12_FRAME_COUNT];
    UINT profilerWindowFrames;
    double profilerSums[9];
    gxDX12ProfilerFrameStats profilerFrameStats[GX_DX12_FRAME_COUNT];
    gxDX12ProfilerFrameStats profilerWindowStats;
    std::string profilerReport;

    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGISwapChain3> swapChain;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> commandQueue;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D12DescriptorHeap> srvHeap;
    ComPtr<ID3D12CommandAllocator> commandAllocators[GX_DX12_FRAME_COUNT];
    ComPtr<ID3D12GraphicsCommandList> commandList;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> renderTargets[GX_DX12_FRAME_COUNT];
    // Diagnostic draw buffers remain frame-local. Production mesh buffers are
    // cached per frame slot and keyed by gxMesh ID + CPU revision. A slot is
    // only mutated after its fence has completed.
    std::vector<gxRendererDX12MeshBuffers*> frameMeshBuffers[GX_DX12_FRAME_COUNT];
    std::map<unsigned long long,gxRendererDX12MeshBuffers*> frameMeshCache[GX_DX12_FRAME_COUNT];
    std::vector<gxRendererDX12MeshBuffers*> frameMeshRetiredBuffers[GX_DX12_FRAME_COUNT];
    std::set<unsigned long long> pendingMeshReleaseIds;
    gxDX12FrameUploadArena frameUploadArenas[GX_DX12_FRAME_COUNT];
    std::vector<ComPtr<ID3D12Resource> > frameTextureUploads[GX_DX12_FRAME_COUNT];
    // Transient 2D vertex/constant uploads survive until this frame slot's
    // fence completes. They are reclaimed on reuse, never while the GPU reads.
    std::vector<ComPtr<ID3D12Resource> > frameDynamicResources[GX_DX12_FRAME_COUNT];
    std::vector<gxDX12TransientTextureEntry> frameTransientTextures[GX_DX12_FRAME_COUNT];
    std::map<unsigned long long,gxDX12TextureEntry> textureCache;
    // Canvas-backed DX12 render targets are keyed by the stable gxCanvas ID.
    // Keep this registry on the implementation, not at namespace scope, so
    // resize, frame submission, release and shutdown share one lifetime map.
    std::map<unsigned long long,gxDX12CanvasRenderTarget> canvasRenderTargets;

    // Optional standalone indexed-cube test path. Production BlitzDX scene
    // rendering uses drawMesh() and leaves this diagnostic path disabled.
    ComPtr<ID3D12RootSignature> meshRootSignature;
    ComPtr<ID3D12PipelineState> meshPipelineState;
    ComPtr<ID3D12RootSignature> postFXRootSignature;
    ComPtr<ID3D12PipelineState> postFXBloomPipelineState;
    ComPtr<ID3D12PipelineState> postFXGodRaysPipelineState;
    ComPtr<ID3D12PipelineState> postFXCompositePipelineState;
    // Engine draws use PSOs selected by surface blend and scene depth mode.
    // [0..3] = replace/alpha/multiply/add, [0..2] = normal/disabled/compare-only.
    ComPtr<ID3D12PipelineState> enginePipelineStates[4][3][2][2][2];
    ComPtr<ID3D12PipelineState> engineHDRSinglePipelineStates[4][3][2][2][2];
    ComPtr<ID3D12PipelineState> engineHDRPipelineStates[4][3][2][2][2];
    ComPtr<ID3D12Resource> meshVertexBuffer;
    ComPtr<ID3D12Resource> meshIndexBuffer;
    D3D12_VERTEX_BUFFER_VIEW meshVertexBufferView;
    D3D12_INDEX_BUFFER_VIEW meshIndexBufferView;

    ComPtr<ID3D12DescriptorHeap> dsvHeap;
    ComPtr<ID3D12Resource> depthBuffer;
    UINT dsvDescriptorSize;
    DWORD animationStartMilliseconds;

    gxRendererDX12Impl():
        window(0), width(0), height(0), frameIndex(0), rtvDescriptorSize(0),
        nextFenceValue(0), fenceEvent(0), initialized(false), suspended(false),
        deviceLost(false), hardwareAcceleration(false), drawTestPattern(false), frameOpen(false),
        frameSubmitted(false), pendingResize(false),pendingWidth(0),pendingHeight(0),
        materialShininess(0.0f),materialRoughness(1.0f),materialMetallic(0.0f),lightCount(0),
        fogStart(1.0f),fogEnd(1000.0f),fogDensity(1.0f),fogMode(0),
        activeTextureStageCount(0),activeRenderFeatures(0),
        activeBlendMode(0),alphaTestEnabled(false),alphaReference(0.5f),activeDepthMode(0),
        shadowPassActive(false),shadowCascadeIndex(0),shadowEnabled(false),shadowStrength(1.0f),shadowDistance(250.0f),
        shadowCascadeLambda(0.65f),shadowBias(0.0015f),shadowPCFRadius(1.0f),shadowResolution(1024),
        shadowMapState(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        srvDescriptorSize(0),nextTextureDescriptor(2),postFXEnabled(false),ssrMaterialWriteActive(false),postFXDirtTexture(0),
        dsvDescriptorSize(0),animationStartMilliseconds(0){
        profilerReadbackMapped=0;
        profilerTimestampFrequency=0;
        profilerAvailable=false;
        profilerWindowFrames=0;
        memset(&postFXSettings,0,sizeof(postFXSettings));
        memset(profilerFramePending,0,sizeof(profilerFramePending));
        memset(profilerFrameStart,0,sizeof(profilerFrameStart));
        memset(profilerFenceWaitMs,0,sizeof(profilerFenceWaitMs));
        memset(profilerCpuBuildMs,0,sizeof(profilerCpuBuildMs));
        memset(profilerPresentMs,0,sizeof(profilerPresentMs));
        memset(profilerGodRaysEnabled,0,sizeof(profilerGodRaysEnabled));
        memset(profilerBloomEnabled,0,sizeof(profilerBloomEnabled));
        memset(profilerRayResolution,0,sizeof(profilerRayResolution));
        memset(profilerRaySamples,0,sizeof(profilerRaySamples));
        memset(profilerSums,0,sizeof(profilerSums));
        memset(&profilerQpcFrequency,0,sizeof(profilerQpcFrequency));
        QueryPerformanceFrequency(&profilerQpcFrequency);
        postFXSettings.hdr0[0]=0.0f; postFXSettings.hdr0[1]=1.0f; postFXSettings.hdr0[2]=0.18f; postFXSettings.hdr0[3]=4.0f;
        postFXSettings.hdr1[0]=0.5f; postFXSettings.hdr1[1]=0.2f; postFXSettings.hdr1[2]=1.0f; postFXSettings.hdr1[3]=0.0f;
        postFXSettings.hdr2[0]=1.0f;
        for(int i=0;i<3;++i){ postFXSettings.hdrWhiteBalance[i]=1.0f; postFXSettings.hdrTint[i]=1.0f; postFXSettings.bloomTintClamp[i]=1.0f; }
        postFXSettings.bloom0[0]=0.0f; postFXSettings.bloom0[1]=1.0f; postFXSettings.bloom0[2]=0.5f; postFXSettings.bloom0[3]=1.0f;
        postFXSettings.bloomTintClamp[3]=10.0f;
        postFXSettings.vignette0[0]=0.0f; postFXSettings.vignette0[1]=0.75f; postFXSettings.vignette0[2]=0.5f; postFXSettings.vignette0[3]=1.0f;
        postFXSettings.vignette1[0]=0.5f; postFXSettings.vignette1[1]=0.5f;
        postFXSettings.vignette1[3]=1.0f;
        postFXSettings.chromatic0[0]=0.0f; postFXSettings.chromatic0[1]=0.2f; postFXSettings.chromatic0[2]=2.0f;
        postFXSettings.chromatic1[0]=0.0f; postFXSettings.chromatic1[1]=1.0f; postFXSettings.chromatic1[2]=1.0f; postFXSettings.chromatic1[3]=0.0f;
        postFXSettings.chromatic2[0]=1.0f;
        postFXSettings.fxaa[0]=0.0f; postFXSettings.fxaa[1]=0.75f; postFXSettings.fxaa[2]=0.125f; postFXSettings.fxaa[3]=0.0312f;
        postFXSettings.dof0[0]=0.0f; postFXSettings.dof0[1]=1.0f; postFXSettings.dof0[2]=15.0f; postFXSettings.dof0[3]=5.0f;
        postFXSettings.dof1[0]=0.0f; postFXSettings.dof1[1]=0.5f; postFXSettings.dof1[2]=0.5f; postFXSettings.dof1[3]=5.0f;
        postFXSettings.dof2[0]=1.5f; postFXSettings.dof2[1]=16.0f; postFXSettings.dof2[2]=1.0f; postFXSettings.dof2[3]=1.0f;
        postFXSettings.dof3[0]=1.2f; postFXSettings.dof3[1]=2.5f; postFXSettings.dof3[2]=6.0f; postFXSettings.dof3[3]=0.25f;
        postFXSettings.depthParams[0]=-0.1f; postFXSettings.depthParams[1]=1.001f; postFXSettings.depthParams[2]=0.1f; postFXSettings.depthParams[3]=1000.0f;
        postFXSettings.motion0[0]=0.0f; postFXSettings.motion0[1]=0.75f; postFXSettings.motion0[2]=180.0f; postFXSettings.motion0[3]=8.0f;
        postFXSettings.motion1[0]=32.0f; postFXSettings.motion1[1]=0.5f; postFXSettings.motion1[2]=1.0f; postFXSettings.motion1[3]=0.25f;
        postFXSettings.motion2[0]=0.75f;
        postFXSettings.ssr0[0]=0.0f; postFXSettings.ssr0[1]=1.0f; postFXSettings.ssr0[2]=50.0f; postFXSettings.ssr0[3]=0.65f;
        postFXSettings.ssr1[0]=32.0f; postFXSettings.ssr1[1]=8.0f; postFXSettings.ssr1[2]=0.25f; postFXSettings.ssr1[3]=0.15f;
        postFXSettings.ssr2[0]=0.5f; postFXSettings.ssr2[1]=1.0f; postFXSettings.ssr2[2]=1.0f;
        postFXSettings.ssr3[0]=0.0f; postFXSettings.ssr3[1]=0.82f; postFXSettings.ssr3[2]=0.035f; postFXSSRProbeTexture=0;
        postFXSettings.godRays0[0]=0.0f; postFXSettings.godRays0[1]=0.75f;
        postFXSettings.godRays0[2]=0.30f; postFXSettings.godRays0[3]=0.85f;
        postFXSettings.godRays1[0]=0.95f; postFXSettings.godRays1[1]=0.25f;
        postFXSettings.godRays1[2]=0.5f; postFXSettings.godRays1[3]=0.15f;
        postFXSettings.godRays2[0]=0.50f; postFXSettings.godRays2[1]=20.0f;
        postFXSettings.godRays2[2]=0.0f; postFXSettings.godRays2[3]=0.0f;
        postFXSettings.godRays3[0]=0.70f; postFXSettings.godRays3[1]=0.0f;
        postFXSettings.godRays3[2]=2.0f;
        postFXInclude2D=true; depthState=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        overlayActive=false; overlayPrepared=false;
        cameraViewCaptured=false; havePreviousCameraView=false;
        godRaysSourceCaptured=false; previousGodRaysSourceX=0.5f; previousGodRaysSourceY=0.15f;
        previousGodRaysResolutionScale=0.50f;
        memset(previousCameraView,0,sizeof(previousCameraView));
        memset(currentCameraView,0,sizeof(currentCameraView));
        memset(currentCameraProjection,0,sizeof(currentCameraProjection));
        cameraMotionX=cameraMotionY=cameraZoomMotion=0.0f;
        previousSSRProjectionScaleX=previousSSRProjectionScaleY=1.0f;
        graphicsBindingsInitialized=false;
        boundPipelineState=0;
        for(int stage=0;stage<8;++stage){ boundTexture2D[stage]=UINT_MAX; boundTextureCube[stage]=UINT_MAX; }
        memset(&activeViewport,0,sizeof(activeViewport));
        memset(&activeScissor,0,sizeof(activeScissor));
        memset(&savedDisplayViewport,0,sizeof(savedDisplayViewport));
        memset(&savedDisplayScissor,0,sizeof(savedDisplayScissor));
        memset(&savedOverlayViewport,0,sizeof(savedOverlayViewport));
        memset(&savedOverlayScissor,0,sizeof(savedOverlayScissor));
        memset(&meshVertexBufferView, 0, sizeof(meshVertexBufferView));
        memset(&meshIndexBufferView, 0, sizeof(meshIndexBufferView));
        memset(shadowViewProjection,0,sizeof(shadowViewProjection));
        memset(shadowCascadeSplits,0,sizeof(shadowCascadeSplits));
        ambientColor[0]=ambientColor[1]=ambientColor[2]=0.5f;
        materialColor[0]=materialColor[1]=materialColor[2]=materialColor[3]=1.0f;
        memset(lights,0,sizeof(lights));
        fogColor[0]=fogColor[1]=fogColor[2]=0.0f;
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i){
            frameFenceValues[i]=0;
            hdrSceneStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            bloomStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            overlayStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            transientTextureDescriptorCursor[i]=GX_DX12_TRANSIENT_DESCRIPTOR_BASE+
                i*GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME;
        }
    }

    void setError(const std::string &message, HRESULT result){
        lastError = gxDX12ResultText(message.c_str(), result);
        if(gxDX12IsDeviceLostResult(result)) deviceLost = true;
    }

    double profilerElapsedMs(const LARGE_INTEGER &start,const LARGE_INTEGER &finish) const{
        if(profilerQpcFrequency.QuadPart<=0) return 0.0;
        return ((double)(finish.QuadPart-start.QuadPart)*1000.0)/
            (double)profilerQpcFrequency.QuadPart;
    }

    bool createTimestampProfiler(){
        profilerAvailable=false;
        profilerTimestampFrequency=0;
        char profilingEnabled[16]={0};
        DWORD profilingLength=GetEnvironmentVariableA("BLITZDX_ENABLE_PROFILING",
            profilingEnabled,sizeof(profilingEnabled));
        if(profilingLength==0 || profilingEnabled[0]!='1') return true;
        if(!device || !commandQueue) return true;
        if(profilerQpcFrequency.QuadPart<=0){
            profilerReport="BlitzDX GPU profiler unavailable: QueryPerformanceFrequency failed.";
            return true;
        }

        HRESULT hr=commandQueue->GetTimestampFrequency(&profilerTimestampFrequency);
        if(FAILED(hr) || profilerTimestampFrequency==0){
            profilerReport="BlitzDX GPU profiler unavailable: the DirectX 12 command queue did not provide a timestamp frequency.";
            return true;
        }

        D3D12_QUERY_HEAP_DESC queryDesc;
        memset(&queryDesc,0,sizeof(queryDesc));
        queryDesc.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        queryDesc.Count=GX_DX12_FRAME_COUNT*GX_DX12_PROFILE_QUERY_COUNT;
        hr=device->CreateQueryHeap(&queryDesc,IID_PPV_ARGS(&profilerQueryHeap));
        if(FAILED(hr)){
            profilerQueryHeap.Reset();
            profilerReport="BlitzDX GPU profiler unavailable: creating the timestamp query heap failed.";
            return true; // Profiling is optional; never fail renderer initialization.
        }

        D3D12_HEAP_PROPERTIES heapProperties;
        memset(&heapProperties,0,sizeof(heapProperties));
        heapProperties.Type=D3D12_HEAP_TYPE_READBACK;
        heapProperties.CreationNodeMask=1;
        heapProperties.VisibleNodeMask=1;

        D3D12_RESOURCE_DESC bufferDesc;
        memset(&bufferDesc,0,sizeof(bufferDesc));
        bufferDesc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        bufferDesc.Width=(UINT64)GX_DX12_FRAME_COUNT*GX_DX12_PROFILE_QUERY_COUNT*sizeof(UINT64);
        bufferDesc.Height=1;
        bufferDesc.DepthOrArraySize=1;
        bufferDesc.MipLevels=1;
        bufferDesc.SampleDesc.Count=1;
        bufferDesc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        hr=device->CreateCommittedResource(&heapProperties,D3D12_HEAP_FLAG_NONE,&bufferDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,0,IID_PPV_ARGS(&profilerReadbackBuffer));
        if(FAILED(hr)){
            profilerQueryHeap.Reset();
            profilerReadbackBuffer.Reset();
            profilerReport="BlitzDX GPU profiler unavailable: creating the timestamp readback buffer failed.";
            return true;
        }

        const SIZE_T readbackBytes=(SIZE_T)bufferDesc.Width;
        D3D12_RANGE readRange;
        readRange.Begin=0;
        readRange.End=readbackBytes;
        void *mapped=0;
        hr=profilerReadbackBuffer->Map(0,&readRange,&mapped);
        if(FAILED(hr) || !mapped){
            profilerQueryHeap.Reset();
            profilerReadbackBuffer.Reset();
            profilerReport="BlitzDX GPU profiler unavailable: mapping the timestamp readback buffer failed.";
            return true;
        }

        profilerReadbackMapped=(UINT64*)mapped;
        profilerAvailable=true;
        profilerReport="BlitzDX GPU profiler initialized. Timestamp results will be reported as 60-frame averages.";
        return true;
    }

    void writeProfilerTimestamp(UINT frame,UINT slot){
        if(!profilerAvailable || !commandList || !profilerQueryHeap) return;
        commandList->EndQuery(profilerQueryHeap.Get(),D3D12_QUERY_TYPE_TIMESTAMP,
            frame*GX_DX12_PROFILE_QUERY_COUNT+slot);
    }

    void recordResourceBarrier(UINT count,const D3D12_RESOURCE_BARRIER *barriers){
        if(!commandList || !barriers || !count) return;
        commandList->ResourceBarrier(count,barriers);
        if(profilerAvailable && frameIndex<GX_DX12_FRAME_COUNT)
            profilerFrameStats[frameIndex].resourceBarriers+=count;
    }

    void resolveProfilerTimestamps(UINT frame){
        if(!profilerAvailable || !commandList || !profilerQueryHeap || !profilerReadbackBuffer) return;
        const UINT firstQuery=frame*GX_DX12_PROFILE_QUERY_COUNT;
        const UINT64 destinationOffset=(UINT64)firstQuery*sizeof(UINT64);
        commandList->ResolveQueryData(profilerQueryHeap.Get(),D3D12_QUERY_TYPE_TIMESTAMP,
            firstQuery,GX_DX12_PROFILE_QUERY_COUNT,profilerReadbackBuffer.Get(),destinationOffset);
    }

    void consumeProfilerFrame(UINT frame){
        if(!profilerAvailable || !profilerReadbackMapped || !profilerFramePending[frame]) return;
        profilerFramePending[frame]=false;
        const UINT64 *timestamps=profilerReadbackMapped+frame*GX_DX12_PROFILE_QUERY_COUNT;
        // Reject an unresolved/stale query block rather than reporting a bogus
        // wraparound duration. A valid D3D12 timestamp block is monotonic.
        if(timestamps[GX_DX12_PROFILE_SCENE_BEGIN]==0 ||
           timestamps[GX_DX12_PROFILE_COMPOSITE_END]<timestamps[GX_DX12_PROFILE_SCENE_BEGIN] ||
           timestamps[GX_DX12_PROFILE_SCENE_END]<timestamps[GX_DX12_PROFILE_SCENE_BEGIN] ||
           timestamps[GX_DX12_PROFILE_BLOOM_END]<timestamps[GX_DX12_PROFILE_BLOOM_BEGIN] ||
           timestamps[GX_DX12_PROFILE_RAYS_END]<timestamps[GX_DX12_PROFILE_RAYS_BEGIN] ||
           timestamps[GX_DX12_PROFILE_COMPOSITE_END]<timestamps[GX_DX12_PROFILE_COMPOSITE_BEGIN]) return;
        // Each pair encloses one GPU stage. Timestamp subtraction is unsigned
        // by design, matching D3D12's monotonically increasing queue counter.
        const double sceneMs=(double)(timestamps[GX_DX12_PROFILE_SCENE_END]-timestamps[GX_DX12_PROFILE_SCENE_BEGIN])*1000.0/(double)profilerTimestampFrequency;
        const double bloomMs=(double)(timestamps[GX_DX12_PROFILE_BLOOM_END]-timestamps[GX_DX12_PROFILE_BLOOM_BEGIN])*1000.0/(double)profilerTimestampFrequency;
        const double raysMs=(double)(timestamps[GX_DX12_PROFILE_RAYS_END]-timestamps[GX_DX12_PROFILE_RAYS_BEGIN])*1000.0/(double)profilerTimestampFrequency;
        const double compositeMs=(double)(timestamps[GX_DX12_PROFILE_COMPOSITE_END]-timestamps[GX_DX12_PROFILE_COMPOSITE_BEGIN])*1000.0/(double)profilerTimestampFrequency;
        const double totalGpuMs=(double)(timestamps[GX_DX12_PROFILE_COMPOSITE_END]-timestamps[GX_DX12_PROFILE_SCENE_BEGIN])*1000.0/(double)profilerTimestampFrequency;

        profilerSums[0]+=sceneMs;
        profilerSums[1]+=bloomMs;
        profilerSums[2]+=raysMs;
        profilerSums[3]+=compositeMs;
        profilerSums[4]+=totalGpuMs;
        profilerSums[5]+=profilerCpuBuildMs[frame];
        profilerSums[6]+=profilerFenceWaitMs[frame];
        profilerSums[7]+=profilerPresentMs[frame];
        const double cpuOtherMs=profilerCpuBuildMs[frame]-
            profilerFrameStats[frame].meshDrawCpuMs-
            profilerFrameStats[frame].draw2DCpuMs-
            profilerFrameStats[frame].postFXCpuMs;
        profilerWindowStats.meshDrawCpuMs+=profilerFrameStats[frame].meshDrawCpuMs;
        profilerWindowStats.draw2DCpuMs+=profilerFrameStats[frame].draw2DCpuMs;
        profilerWindowStats.postFXCpuMs+=profilerFrameStats[frame].postFXCpuMs;
        profilerWindowStats.meshDrawCalls+=profilerFrameStats[frame].meshDrawCalls;
        profilerWindowStats.draw2DDrawCalls+=profilerFrameStats[frame].draw2DDrawCalls;
        profilerWindowStats.triangles+=profilerFrameStats[frame].triangles;
        profilerWindowStats.vertices2D+=profilerFrameStats[frame].vertices2D;
        profilerWindowStats.resourceBarriers+=profilerFrameStats[frame].resourceBarriers;
        profilerWindowStats.pipelineBinds+=profilerFrameStats[frame].pipelineBinds;
        profilerWindowStats.pipelineCacheSkips+=profilerFrameStats[frame].pipelineCacheSkips;
        profilerWindowStats.meshCacheHits+=profilerFrameStats[frame].meshCacheHits;
        profilerWindowStats.meshCacheMisses+=profilerFrameStats[frame].meshCacheMisses;
        profilerWindowStats.textureCacheHits+=profilerFrameStats[frame].textureCacheHits;
        profilerWindowStats.textureCacheMisses+=profilerFrameStats[frame].textureCacheMisses;
        profilerWindowStats.descriptorWrites+=profilerFrameStats[frame].descriptorWrites;
        profilerWindowStats.uploadAllocations+=profilerFrameStats[frame].uploadAllocations;
        profilerWindowStats.uploadBytes+=profilerFrameStats[frame].uploadBytes;
        profilerWindowStats.constantBufferBytes+=profilerFrameStats[frame].constantBufferBytes;
        profilerSums[8]+= (cpuOtherMs>0.0 ? cpuOtherMs : 0.0);
        ++profilerWindowFrames;

        if(profilerWindowFrames>=60){
            const double divisor=(double)profilerWindowFrames;
            char report[2400];
            const double otherCpuMs=profilerSums[8]/divisor;
            sprintf_s(report,sizeof(report),
                "BlitzDX CPU/GPU profiler (avg %u frames, %ux%u): GPU scene %.3f ms | Bloom %.3f ms | God Rays %.3f ms | Composite %.3f ms | GPU total %.3f ms | CPU record %.3f ms (mesh %.3f, 2D %.3f, PostFX %.3f, other %.3f ms) | Fence wait %.3f ms | Present+signal %.3f ms | Draws %.1f mesh / %.1f 2D, %.1f triangles | Barriers %.1f | PSO binds %.1f / cached skips %.1f | Mesh cache %.1f hit / %.1f miss | Texture cache %.1f hit / %.1f miss | SRV writes %.1f | Uploads %.1f alloc, %.1f KB (CB %.1f KB) | God Rays %s, Bloom %s, %u samples, %.0f%% resolution",
                profilerWindowFrames,width,height,
                profilerSums[0]/divisor,profilerSums[1]/divisor,
                profilerSums[2]/divisor,profilerSums[3]/divisor,
                profilerSums[4]/divisor,profilerSums[5]/divisor,
                profilerWindowStats.meshDrawCpuMs/divisor,
                profilerWindowStats.draw2DCpuMs/divisor,
                profilerWindowStats.postFXCpuMs/divisor,otherCpuMs,
                profilerSums[6]/divisor,profilerSums[7]/divisor,
                (double)profilerWindowStats.meshDrawCalls/divisor,
                (double)profilerWindowStats.draw2DDrawCalls/divisor,
                (double)profilerWindowStats.triangles/divisor,
                (double)profilerWindowStats.resourceBarriers/divisor,
                (double)profilerWindowStats.pipelineBinds/divisor,
                (double)profilerWindowStats.pipelineCacheSkips/divisor,
                (double)profilerWindowStats.meshCacheHits/divisor,
                (double)profilerWindowStats.meshCacheMisses/divisor,
                (double)profilerWindowStats.textureCacheHits/divisor,
                (double)profilerWindowStats.textureCacheMisses/divisor,
                (double)profilerWindowStats.descriptorWrites/divisor,
                (double)profilerWindowStats.uploadAllocations/divisor,
                (double)profilerWindowStats.uploadBytes/divisor/1024.0,
                (double)profilerWindowStats.constantBufferBytes/divisor/1024.0,
                profilerGodRaysEnabled[frame]?"ON":"OFF",
                profilerBloomEnabled[frame]?"ON":"OFF",
                profilerRaySamples[frame],profilerRayResolution[frame]);
            profilerReport=report;
            memset(profilerSums,0,sizeof(profilerSums));
            memset(&profilerWindowStats,0,sizeof(profilerWindowStats));
            profilerWindowFrames=0;
        }
    }

    std::string takeProfilerReport(){
        std::string report=profilerReport;
        profilerReport.clear();
        return report;
    }

    bool waitForFenceValue(UINT64 value){
        if(!fence || value==0) return true;
        if(!fenceEvent){
            lastError = "The DirectX 12 fence event is not available.";
            return false;
        }
        UINT64 completedValue = fence->GetCompletedValue();
        if(completedValue == UINT64_MAX){
            HRESULT reason = device ? device->GetDeviceRemovedReason() : DXGI_ERROR_DEVICE_REMOVED;
            setError("ID3D12Fence::GetCompletedValue (device removed)", FAILED(reason) ? reason : DXGI_ERROR_DEVICE_REMOVED);
            return false;
        }
        if(completedValue >= value) return true;
        HRESULT result = fence->SetEventOnCompletion(value, fenceEvent);
        if(FAILED(result)){
            setError("ID3D12Fence::SetEventOnCompletion", result);
            return false;
        }
        DWORD waitResult = WaitForSingleObject(fenceEvent, INFINITE);
        if(waitResult != WAIT_OBJECT_0){
            setError("WaitForSingleObject", HRESULT_FROM_WIN32(GetLastError()));
            return false;
        }
        return true;
    }

    bool waitForFrame(UINT index){
        return waitForFenceValue(frameFenceValues[index]);
    }

    bool waitForGPU(){
        if(!commandQueue || !fence || deviceLost) return !deviceLost;
        UINT64 value = ++nextFenceValue;
        HRESULT result = commandQueue->Signal(fence.Get(), value);
        if(FAILED(result)){
            setError("ID3D12CommandQueue::Signal", result);
            return false;
        }
        if(!waitForFenceValue(value)) return false;
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i) frameFenceValues[i]=0;
        return true;
    }

    void releaseBackBuffers(){
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i) renderTargets[i].Reset();
    }

    bool createBackBufferViews(){
        if(!device || !swapChain || !rtvHeap) return false;

        D3D12_CPU_DESCRIPTOR_HANDLE handle = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i){
            HRESULT result = swapChain->GetBuffer(i, IID_PPV_ARGS(&renderTargets[i]));
            if(FAILED(result)){
                setError("IDXGISwapChain::GetBuffer", result);
                return false;
            }
            device->CreateRenderTargetView(renderTargets[i].Get(), 0, handle);
            handle.ptr += rtvDescriptorSize;
        }
        return true;
    }

    void releasePostFXTargets(){
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i){
            hdrSceneTargets[i].Reset();
            bloomTargets[i].Reset();
            overlayTargets[i].Reset();
            ssrMaterialTargets[i].Reset();
            ssrHistoryTargets[i].Reset();
            ssrHistoryMetaTargets[i].Reset();
            godRaysTargets[i].Reset();
            hdrSceneStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            bloomStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            overlayStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrMaterialStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrHistoryStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrHistoryMetaStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            godRaysStates[i]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrHistoryValid[i]=false;
            godRaysHistoryValid[i]=false;
        }
        overlayActive=false;
        overlayPrepared=false;
        ssrMaterialWriteActive=false;
    }

    bool createPostFXResources(){
        if(!device || !srvHeap || !rtvHeap || width==0 || height==0) return false;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT formatSupport;
        memset(&formatSupport,0,sizeof(formatSupport));
        formatSupport.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        HRESULT supportResult=device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,
            &formatSupport,sizeof(formatSupport));
        if(FAILED(supportResult) ||
           (formatSupport.Support1&D3D12_FORMAT_SUPPORT1_RENDER_TARGET)==0 ||
           (formatSupport.Support1&D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)==0){
            setError("The DX12 device does not support RGBA16F render targets and shader sampling.",
                FAILED(supportResult)?supportResult:E_FAIL);
            return false;
        }

        D3D12_HEAP_PROPERTIES heap;
        memset(&heap,0,sizeof(heap));
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=1;
        heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc;
        memset(&desc,0,sizeof(desc));
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.DepthOrArraySize=1;
        desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE clearValue;
        memset(&clearValue,0,sizeof(clearValue));
        clearValue.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        clearValue.Color[3]=1.0f;

        for(UINT frame=0;frame<GX_DX12_FRAME_COUNT;++frame){
            const UINT widths[7]={width,(width+1u)/2u,width,width,width,width,width};
            const UINT heights[7]={height,(height+1u)/2u,height,height,height,height,height};
            const DXGI_FORMAT targetFormats[7]={DXGI_FORMAT_R16G16B16A16_FLOAT,
                DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
                DXGI_FORMAT_R8G8_UNORM,DXGI_FORMAT_R16G16B16A16_FLOAT,
                DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R16G16B16A16_FLOAT};
            for(UINT kind=0;kind<7;++kind){
                desc.Width=widths[kind] ? widths[kind] : 1u;
                desc.Height=heights[kind] ? heights[kind] : 1u;
                const DXGI_FORMAT targetFormat=targetFormats[kind];
                desc.Format=targetFormat;
                D3D12_CLEAR_VALUE resourceClear=clearValue;
                resourceClear.Format=targetFormat;
                if(kind==2 || kind==4 || kind==5) resourceClear.Color[3]=0.0f;
                if(kind==3){ resourceClear.Color[0]=1.0f; resourceClear.Color[1]=0.0f; }
                ComPtr<ID3D12Resource> *resourcePointer=0;
                if(kind==0) resourcePointer=&hdrSceneTargets[frame];
                else if(kind==1) resourcePointer=&bloomTargets[frame];
                else if(kind==2) resourcePointer=&overlayTargets[frame];
                else if(kind==3) resourcePointer=&ssrMaterialTargets[frame];
                else if(kind==4) resourcePointer=&ssrHistoryTargets[frame];
                else if(kind==5) resourcePointer=&ssrHistoryMetaTargets[frame];
                else resourcePointer=&godRaysTargets[frame];
                // Create into a raw COM pointer, then transfer ownership to the
                // selected WRL ComPtr. IID_PPV_ARGS cannot take a ComPtr* here.
                ID3D12Resource *createdResource=0;
                HRESULT hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,&resourceClear,IID_PPV_ARGS(&createdResource));
                if(SUCCEEDED(hr)) resourcePointer->Attach(createdResource);
                if(FAILED(hr)){
                    const char *resourceName=kind==0 ? "Creating the DX12 RGBA16F HDR scene target" :
                        (kind==1 ? "Creating the DX12 half-resolution bloom target" :
                         (kind==2 ? "Creating the DX12 transparent 2D overlay target" :
                          (kind==3 ? "Creating the DX12 SSR material roughness target" :
                           (kind==4 ? "Creating the DX12 SSR temporal color history target" :
                            (kind==5 ? "Creating the DX12 SSR temporal surface history target" :
                                      "Creating the DX12 God Rays temporal history target")))));
                    setError(resourceName,hr);
                    releasePostFXTargets();
                    return false;
                }
                D3D12_RENDER_TARGET_VIEW_DESC rtvDesc;
                memset(&rtvDesc,0,sizeof(rtvDesc));
                rtvDesc.Format=targetFormat;
                rtvDesc.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
                D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtvHeap->GetCPUDescriptorHandleForHeapStart();
                const UINT rtvIndex=(kind*GX_DX12_FRAME_COUNT)+frame+GX_DX12_FRAME_COUNT;
                rtv.ptr+=(SIZE_T)rtvIndex*(SIZE_T)rtvDescriptorSize;
                device->CreateRenderTargetView(resourcePointer->Get(),&rtvDesc,rtv);

                D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc;
                memset(&srvDesc,0,sizeof(srvDesc));
                srvDesc.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srvDesc.Format=targetFormat;
                srvDesc.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
                srvDesc.Texture2D.MipLevels=1;
                D3D12_CPU_DESCRIPTOR_HANDLE srv=srvHeap->GetCPUDescriptorHandleForHeapStart();
                const UINT srvIndex=GX_DX12_POSTFX_DESCRIPTOR_BASE+frame*7u+kind;
                srv.ptr+=(SIZE_T)srvIndex*(SIZE_T)srvDescriptorSize;
                device->CreateShaderResourceView(resourcePointer->Get(),&srvDesc,srv);
            }
            hdrSceneStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            bloomStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            overlayStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrMaterialStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrHistoryStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrHistoryMetaStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            godRaysStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ssrHistoryValid[frame]=false;
            godRaysHistoryValid[frame]=false;
        }
        // The main depth surface is typeless so it can be sampled by DOF while
        // retaining a D32_FLOAT depth-stencil view for normal scene rendering.
        if(depthBuffer){
            D3D12_SHADER_RESOURCE_VIEW_DESC depthSrv;
            memset(&depthSrv,0,sizeof(depthSrv));
            depthSrv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            depthSrv.Format=DXGI_FORMAT_R32_FLOAT;
            depthSrv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            depthSrv.Texture2D.MipLevels=1;
            D3D12_CPU_DESCRIPTOR_HANDLE depthHandle=srvHeap->GetCPUDescriptorHandleForHeapStart();
            depthHandle.ptr+=(SIZE_T)(GX_DX12_POSTFX_DESCRIPTOR_BASE+GX_DX12_FRAME_COUNT*7u)*(SIZE_T)srvDescriptorSize;
            device->CreateShaderResourceView(depthBuffer.Get(),&depthSrv,depthHandle);
        }
        return true;
    }

    bool createPostFXPipeline(){
        if(!device || !srvHeap) return false;
        D3D12_DESCRIPTOR_RANGE ranges[11];
        memset(ranges,0,sizeof(ranges));
        for(UINT i=0;i<11;++i){
            ranges[i].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            ranges[i].NumDescriptors=1;
            ranges[i].BaseShaderRegister=i;
            ranges[i].RegisterSpace=0;
            ranges[i].OffsetInDescriptorsFromTableStart=D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        }
        D3D12_ROOT_PARAMETER parameters[12];
        memset(parameters,0,sizeof(parameters));
        parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable.NumDescriptorRanges=1;
        parameters[0].DescriptorTable.pDescriptorRanges=&ranges[0];
        parameters[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[1].DescriptorTable.NumDescriptorRanges=1;
        parameters[1].DescriptorTable.pDescriptorRanges=&ranges[1];
        parameters[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[2].DescriptorTable.NumDescriptorRanges=1;
        parameters[2].DescriptorTable.pDescriptorRanges=&ranges[2];
        parameters[2].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[3].DescriptorTable.NumDescriptorRanges=1;
        parameters[3].DescriptorTable.pDescriptorRanges=&ranges[3];
        parameters[3].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[4].DescriptorTable.NumDescriptorRanges=1;
        parameters[4].DescriptorTable.pDescriptorRanges=&ranges[4];
        parameters[4].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        for(UINT parameter=5;parameter<=8;++parameter){
            parameters[parameter].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[parameter].DescriptorTable.NumDescriptorRanges=1;
            parameters[parameter].DescriptorTable.pDescriptorRanges=&ranges[parameter];
            parameters[parameter].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        for(UINT parameter=9;parameter<=10;++parameter){
            parameters[parameter].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[parameter].DescriptorTable.NumDescriptorRanges=1;
            parameters[parameter].DescriptorTable.pDescriptorRanges=&ranges[parameter];
            parameters[parameter].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        parameters[11].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[11].Descriptor.ShaderRegister=0;
        parameters[11].Descriptor.RegisterSpace=0;
        parameters[11].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;

        D3D12_STATIC_SAMPLER_DESC samplers[2];
        memset(samplers,0,sizeof(samplers));
        samplers[0].Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samplers[0].AddressU=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[0].AddressV=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[0].AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[0].MipLODBias=0.0f;
        samplers[0].MaxAnisotropy=1;
        samplers[0].ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        samplers[0].MinLOD=0.0f;
        samplers[0].MaxLOD=D3D12_FLOAT32_MAX;
        samplers[0].ShaderRegister=0;
        samplers[0].RegisterSpace=0;
        samplers[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        samplers[1]=samplers[0];
        samplers[1].Filter=D3D12_FILTER_MIN_MAG_MIP_POINT;
        samplers[1].ShaderRegister=1;

        D3D12_ROOT_SIGNATURE_DESC rootDesc;
        memset(&rootDesc,0,sizeof(rootDesc));
        rootDesc.NumParameters=12;
        rootDesc.pParameters=parameters;
        rootDesc.NumStaticSamplers=2;
        rootDesc.pStaticSamplers=samplers;
        ComPtr<ID3DBlob> signature;
        ComPtr<ID3DBlob> errors;
        HRESULT hr=D3D12SerializeRootSignature(&rootDesc,D3D_ROOT_SIGNATURE_VERSION_1,&signature,&errors);
        if(FAILED(hr)){
            if(errors && errors->GetBufferPointer()){
                lastError="Serializing the DX12 post-processing root signature failed: ";
                lastError.append((const char*)errors->GetBufferPointer(),errors->GetBufferSize());
            }else setError("Serializing the DX12 post-processing root signature",hr);
            return false;
        }
        hr=device->CreateRootSignature(0,signature->GetBufferPointer(),signature->GetBufferSize(),
            IID_PPV_ARGS(&postFXRootSignature));
        if(FAILED(hr)){ setError("Creating the DX12 post-processing root signature",hr); return false; }

        ComPtr<ID3DBlob> vertexShader,bloomShader,godRaysShader,compositeShader;
        errors.Reset();
        hr=D3DCompile(gxDX12PostFXShader,sizeof(gxDX12PostFXShader)-1,"BlitzDX_PostFX.hlsl",
            0,0,"VSMain","vs_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&vertexShader,&errors);
        if(FAILED(hr)){
            if(errors && errors->GetBufferPointer()){
                lastError="Compiling the DX12 post-processing vertex shader failed: ";
                lastError.append((const char*)errors->GetBufferPointer(),errors->GetBufferSize());
            }else setError("Compiling the DX12 post-processing vertex shader",hr);
            return false;
        }
        errors.Reset();
        hr=D3DCompile(gxDX12PostFXShader,sizeof(gxDX12PostFXShader)-1,"BlitzDX_PostFX.hlsl",
            0,0,"BloomPS","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&bloomShader,&errors);
        if(FAILED(hr)){
            if(errors && errors->GetBufferPointer()){
                lastError="Compiling the DX12 bloom shader failed: ";
                lastError.append((const char*)errors->GetBufferPointer(),errors->GetBufferSize());
            }else setError("Compiling the DX12 bloom shader",hr);
            return false;
        }
        errors.Reset();
        hr=D3DCompile(gxDX12PostFXShader,sizeof(gxDX12PostFXShader)-1,"BlitzDX_PostFX.hlsl",
            0,0,"GodRaysPS","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&godRaysShader,&errors);
        if(FAILED(hr)){
            if(errors && errors->GetBufferPointer()){
                lastError="Compiling the DX12 God Rays shader failed: ";
                lastError.append((const char*)errors->GetBufferPointer(),errors->GetBufferSize());
            }else setError("Compiling the DX12 God Rays shader",hr);
            return false;
        }
        errors.Reset();
        hr=D3DCompile(gxDX12PostFXShader,sizeof(gxDX12PostFXShader)-1,"BlitzDX_PostFX.hlsl",
            0,0,"CompositePS","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&compositeShader,&errors);
        if(FAILED(hr)){
            if(errors && errors->GetBufferPointer()){
                lastError="Compiling the DX12 post-processing composite shader failed: ";
                lastError.append((const char*)errors->GetBufferPointer(),errors->GetBufferSize());
            }else setError("Compiling the DX12 post-processing composite shader",hr);
            return false;
        }

        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
        memset(&desc,0,sizeof(desc));
        desc.pRootSignature=postFXRootSignature.Get();
        desc.VS.pShaderBytecode=vertexShader->GetBufferPointer();
        desc.VS.BytecodeLength=vertexShader->GetBufferSize();
        desc.BlendState.RenderTarget[0].BlendEnable=FALSE;
        desc.BlendState.RenderTarget[0].LogicOpEnable=FALSE;
        desc.BlendState.RenderTarget[0].SrcBlend=D3D12_BLEND_ONE;
        desc.BlendState.RenderTarget[0].DestBlend=D3D12_BLEND_ZERO;
        desc.BlendState.RenderTarget[0].BlendOp=D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[0].SrcBlendAlpha=D3D12_BLEND_ONE;
        desc.BlendState.RenderTarget[0].DestBlendAlpha=D3D12_BLEND_ZERO;
        desc.BlendState.RenderTarget[0].BlendOpAlpha=D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[0].LogicOp=D3D12_LOGIC_OP_NOOP;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.SampleMask=UINT_MAX;
        desc.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable=TRUE;
        desc.DepthStencilState.DepthEnable=FALSE;
        desc.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        desc.DepthStencilState.StencilEnable=FALSE;
        desc.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets=1;
        desc.SampleDesc.Count=1;
        desc.DSVFormat=DXGI_FORMAT_UNKNOWN;
        desc.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.PS.pShaderBytecode=bloomShader->GetBufferPointer();
        desc.PS.BytecodeLength=bloomShader->GetBufferSize();
        hr=device->CreateGraphicsPipelineState(&desc,IID_PPV_ARGS(&postFXBloomPipelineState));
        if(FAILED(hr)){ setError("Creating the DX12 bloom pipeline state",hr); return false; }

        desc.NumRenderTargets=3;
        desc.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.RTVFormats[1]=DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.RTVFormats[2]=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BlendState.RenderTarget[1]=desc.BlendState.RenderTarget[0];
        desc.BlendState.RenderTarget[2]=desc.BlendState.RenderTarget[0];
        // God Rays use a single RGBA16F target at the user-selected internal
        // resolution. The resource stays full-size; only the raster viewport
        // is reduced, so the percentage can change without reallocating it.
        desc.NumRenderTargets=1;
        desc.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;
        // D3D12 requires every RTVFormats entry beyond NumRenderTargets to be
        // DXGI_FORMAT_UNKNOWN. The three-target composite setup above leaves
        // stale formats in slots 1 and 2; passing those into this one-target
        // God Rays PSO makes CreateGraphicsPipelineState fail with E_INVALIDARG.
        for(UINT targetIndex=1;targetIndex<D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;++targetIndex){
            desc.RTVFormats[targetIndex]=DXGI_FORMAT_UNKNOWN;
        }
        desc.PS.pShaderBytecode=godRaysShader->GetBufferPointer();
        desc.PS.BytecodeLength=godRaysShader->GetBufferSize();
        hr=device->CreateGraphicsPipelineState(&desc,IID_PPV_ARGS(&postFXGodRaysPipelineState));
        if(FAILED(hr)){ setError("Creating the DX12 God Rays pipeline state",hr); return false; }

        desc.NumRenderTargets=3;
        desc.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.RTVFormats[1]=DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.RTVFormats[2]=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.PS.pShaderBytecode=compositeShader->GetBufferPointer();
        desc.PS.BytecodeLength=compositeShader->GetBufferSize();
        hr=device->CreateGraphicsPipelineState(&desc,IID_PPV_ARGS(&postFXCompositePipelineState));
        if(FAILED(hr)){ setError("Creating the DX12 post-processing composite pipeline state",hr); return false; }
        return true;
    }

    bool activateSceneAfterOverlay(){
        if(!overlayActive) return true;
        D3D12_RESOURCE_BARRIER barrier;
        memset(&barrier,0,sizeof(barrier));
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource=overlayTargets[frameIndex].Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        recordResourceBarrier(1,&barrier);
        overlayStates[frameIndex]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        bindDisplayRenderTargets(false);
        commandList->RSSetViewports(1,&savedOverlayViewport);
        commandList->RSSetScissorRects(1,&savedOverlayScissor);
        activeViewport=savedOverlayViewport; activeScissor=savedOverlayScissor;
        overlayActive=false;
        resetGraphicsStateCache();
        return true;
    }

    bool activateOverlayTarget(){
        if(postFXInclude2D || activeRenderTargetId || overlayActive) return true;
        if(!frameOpen || !commandList || !overlayTargets[frameIndex]) return false;
        savedOverlayViewport=activeViewport; savedOverlayScissor=activeScissor;
        D3D12_RESOURCE_BARRIER barrier;
        memset(&barrier,0,sizeof(barrier));
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource=overlayTargets[frameIndex].Get();
        barrier.Transition.StateBefore=overlayStates[frameIndex];
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        recordResourceBarrier(1,&barrier);
        overlayStates[frameIndex]=D3D12_RESOURCE_STATE_RENDER_TARGET;
        D3D12_CPU_DESCRIPTOR_HANDLE overlayRTV=rtvHeap->GetCPUDescriptorHandleForHeapStart();
        overlayRTV.ptr+=(SIZE_T)(GX_DX12_FRAME_COUNT*3u+frameIndex)*(SIZE_T)rtvDescriptorSize;
        D3D12_CPU_DESCRIPTOR_HANDLE dsv=dsvHeap->GetCPUDescriptorHandleForHeapStart();
        commandList->OMSetRenderTargets(1,&overlayRTV,FALSE,&dsv);
        if(!overlayPrepared){ const FLOAT clear[4]={0.0f,0.0f,0.0f,0.0f}; commandList->ClearRenderTargetView(overlayRTV,clear,0,0); }
        overlayPrepared=true; overlayActive=true;
        resetGraphicsStateCache();
        return true;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE currentRTV() const{
        if(activeRenderTargetId){
            std::map<unsigned long long,gxDX12CanvasRenderTarget>::const_iterator found=canvasRenderTargets.find(activeRenderTargetId);
            if(found!=canvasRenderTargets.end() && found->second.rtvHeap)
                return found->second.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        }
        D3D12_CPU_DESCRIPTOR_HANDLE handle = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += (SIZE_T)(GX_DX12_FRAME_COUNT+frameIndex) * (SIZE_T)rtvDescriptorSize;
        return handle;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE currentMaterialRTV() const{
        D3D12_CPU_DESCRIPTOR_HANDLE handle=rtvHeap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr+=(SIZE_T)(GX_DX12_FRAME_COUNT*4u+frameIndex)*(SIZE_T)rtvDescriptorSize;
        return handle;
    }

    void bindDisplayRenderTargets(bool overlay){
        D3D12_CPU_DESCRIPTOR_HANDLE color=rtvHeap->GetCPUDescriptorHandleForHeapStart();
        if(overlay)
            color.ptr+=(SIZE_T)(GX_DX12_FRAME_COUNT*3u+frameIndex)*(SIZE_T)rtvDescriptorSize;
        else
            color=currentRTV();
        D3D12_CPU_DESCRIPTOR_HANDLE dsv=dsvHeap->GetCPUDescriptorHandleForHeapStart();
        if(!overlay && ssrMaterialWriteActive){
            D3D12_CPU_DESCRIPTOR_HANDLE targets[2];
            targets[0]=color;
            targets[1]=currentMaterialRTV();
            commandList->OMSetRenderTargets(2,targets,FALSE,&dsv);
        }else{
            commandList->OMSetRenderTargets(1,&color,FALSE,&dsv);
        }
    }

    D3D12_CPU_DESCRIPTOR_HANDLE currentDSV() const{
        if(activeRenderTargetId){
            std::map<unsigned long long,gxDX12CanvasRenderTarget>::const_iterator found=canvasRenderTargets.find(activeRenderTargetId);
            if(found!=canvasRenderTargets.end() && found->second.dsvHeap)
                return found->second.dsvHeap->GetCPUDescriptorHandleForHeapStart();
        }
        return dsvHeap->GetCPUDescriptorHandleForHeapStart();
    }

    UINT currentWidth() const{ return activeRenderTargetId ? activeRenderWidth : width; }
    UINT currentHeight() const{ return activeRenderTargetId ? activeRenderHeight : height; }

    bool uploadCanvasToRenderTarget(gxCanvas *canvas,gxDX12CanvasRenderTarget &target,
                                    const unsigned char *rgba,int sourcePitch){
        if(!canvas || !device || !commandList || !frameOpen || !target.color ||
           target.colorState!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE ||
           target.width==0 || target.height==0){
            lastError="A DX12 render-target upload requires an inactive, shader-readable target and an open frame.";
            return false;
        }
        const UINT rowBytes=target.width*4u;
        std::vector<unsigned char> temporary;
        if(!rgba){
            if(target.width>UINT_MAX/4u || (size_t)target.width*(size_t)target.height>SIZE_MAX/4u){
                lastError="The DX12 render-target source dimensions overflow CPU memory limits.";
                return false;
            }
            temporary.resize((size_t)target.width*(size_t)target.height*4u);
            if(!canvas->copyPixelsRGBA8CPU(&temporary[0],(int)rowBytes)){
                lastError="Reading the DirectDraw backing surface before a DX12 render-target update failed.";
                return false;
            }
            rgba=&temporary[0];
            sourcePitch=(int)rowBytes;
        }
        if(sourcePitch<(int)rowBytes){
            lastError="The DX12 render-target upload pitch is smaller than one RGBA row.";
            return false;
        }

        const D3D12_RESOURCE_DESC textureDesc=target.color->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
        UINT rowCount=0;
        UINT64 rowSize=0,totalBytes=0;
        memset(&footprint,0,sizeof(footprint));
        device->GetCopyableFootprints(&textureDesc,0,1,0,&footprint,&rowCount,&rowSize,&totalBytes);
        if(!totalBytes || rowCount<target.height || rowSize<(UINT64)rowBytes || totalBytes>(UINT64)SIZE_MAX){
            lastError="The DX12 render-target upload footprint is invalid.";
            return false;
        }

        D3D12_HEAP_PROPERTIES uploadHeap;
        memset(&uploadHeap,0,sizeof(uploadHeap));
        uploadHeap.Type=D3D12_HEAP_TYPE_UPLOAD;
        uploadHeap.CreationNodeMask=1;
        uploadHeap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC uploadDesc;
        memset(&uploadDesc,0,sizeof(uploadDesc));
        uploadDesc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        uploadDesc.Width=totalBytes;
        uploadDesc.Height=1;
        uploadDesc.DepthOrArraySize=1;
        uploadDesc.MipLevels=1;
        uploadDesc.SampleDesc.Count=1;
        uploadDesc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> upload;
        HRESULT hr=device->CreateCommittedResource(&uploadHeap,D3D12_HEAP_FLAG_NONE,&uploadDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&upload));
        if(FAILED(hr)){ setError("Creating a DX12 render-target upload buffer",hr); return false; }
        void *mapped=0;
        D3D12_RANGE readRange={0,0};
        hr=upload->Map(0,&readRange,&mapped);
        if(FAILED(hr) || !mapped){ setError("Mapping a DX12 render-target upload buffer",FAILED(hr)?hr:E_FAIL); return false; }
        unsigned char *destination=(unsigned char*)mapped+footprint.Offset;
        for(UINT y=0;y<target.height;++y){
            const unsigned char *sourceRow=rgba+(size_t)y*(size_t)sourcePitch;
            unsigned char *destinationRow=destination+(size_t)y*footprint.Footprint.RowPitch;
            for(UINT x=0;x<target.width;++x){
                const unsigned char *pixel=sourceRow+(size_t)x*4u;
                unsigned char *out=destinationRow+(size_t)x*4u;
                // The offscreen target uses the same BGRA format as the swapchain.
                out[0]=pixel[2]; out[1]=pixel[1]; out[2]=pixel[0]; out[3]=pixel[3];
            }
        }
        D3D12_RANGE writtenRange={0,(SIZE_T)totalBytes};
        upload->Unmap(0,&writtenRange);

        D3D12_RESOURCE_BARRIER barrier;
        memset(&barrier,0,sizeof(barrier));
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource=target.color.Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_DEST;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        recordResourceBarrier(1,&barrier);
        D3D12_TEXTURE_COPY_LOCATION destinationLocation;
        memset(&destinationLocation,0,sizeof(destinationLocation));
        destinationLocation.pResource=target.color.Get();
        destinationLocation.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destinationLocation.SubresourceIndex=0;
        D3D12_TEXTURE_COPY_LOCATION sourceLocation;
        memset(&sourceLocation,0,sizeof(sourceLocation));
        sourceLocation.pResource=upload.Get();
        sourceLocation.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        sourceLocation.PlacedFootprint=footprint;
        commandList->CopyTextureRegion(&destinationLocation,0,0,0,&sourceLocation,0);
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        recordResourceBarrier(1,&barrier);
        frameDynamicResources[frameIndex].push_back(upload);
        target.canvasModification=canvas->getModify();
        return true;
    }

    bool createCanvasRenderTarget(gxCanvas *canvas,gxDX12CanvasRenderTarget &target){
        if(!canvas || !device || !srvHeap || !frameOpen){
            lastError="Creating a DX12 canvas render target requires an initialized renderer and active frame.";
            return false;
        }
        const int widthValue=canvas->getWidth();
        const int heightValue=canvas->getHeight();
        const int flags=canvas->getFlags();
        if(widthValue<=0 || heightValue<=0 || widthValue>16384 || heightValue>16384 ||
           (flags&(gxCanvas::CANVAS_TEX_CUBE|gxCanvas::CANVAS_TEX_SPHERE))){
            lastError="DX12 camera render targets require a valid 2D gxCanvas no larger than 16384 by 16384.";
            return false;
        }
        if(nextTextureDescriptor+1>GX_DX12_PERSISTENT_DESCRIPTOR_LIMIT){
            lastError="The DX12 persistent SRV descriptor cache is full; no slot remains for a render target.";
            return false;
        }
        target.width=(UINT)widthValue;
        target.height=(UINT)heightValue;

        D3D12_HEAP_PROPERTIES defaultHeap;
        memset(&defaultHeap,0,sizeof(defaultHeap));
        defaultHeap.Type=D3D12_HEAP_TYPE_DEFAULT;
        defaultHeap.CreationNodeMask=1;
        defaultHeap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC colorDesc;
        memset(&colorDesc,0,sizeof(colorDesc));
        colorDesc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        colorDesc.Width=target.width;
        colorDesc.Height=target.height;
        colorDesc.DepthOrArraySize=1;
        colorDesc.MipLevels=1;
        colorDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        colorDesc.SampleDesc.Count=1;
        colorDesc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        colorDesc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE colorClear;
        memset(&colorClear,0,sizeof(colorClear));
        colorClear.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        colorClear.Color[3]=1.0f;
        HRESULT hr=device->CreateCommittedResource(&defaultHeap,D3D12_HEAP_FLAG_NONE,&colorDesc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,&colorClear,IID_PPV_ARGS(&target.color));
        if(FAILED(hr)){ setError("Creating a native DX12 canvas color target",hr); return false; }

        D3D12_RESOURCE_DESC depthDesc;
        memset(&depthDesc,0,sizeof(depthDesc));
        depthDesc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        depthDesc.Width=target.width;
        depthDesc.Height=target.height;
        depthDesc.DepthOrArraySize=1;
        depthDesc.MipLevels=1;
        depthDesc.Format=DXGI_FORMAT_D32_FLOAT;
        depthDesc.SampleDesc.Count=1;
        depthDesc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        depthDesc.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE depthClear;
        memset(&depthClear,0,sizeof(depthClear));
        depthClear.Format=DXGI_FORMAT_D32_FLOAT;
        depthClear.DepthStencil.Depth=1.0f;
        hr=device->CreateCommittedResource(&defaultHeap,D3D12_HEAP_FLAG_NONE,&depthDesc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE,&depthClear,IID_PPV_ARGS(&target.depth));
        if(FAILED(hr)){ setError("Creating a native DX12 canvas depth target",hr); return false; }

        D3D12_DESCRIPTOR_HEAP_DESC descriptorDesc;
        memset(&descriptorDesc,0,sizeof(descriptorDesc));
        descriptorDesc.NumDescriptors=1;
        descriptorDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hr=device->CreateDescriptorHeap(&descriptorDesc,IID_PPV_ARGS(&target.rtvHeap));
        if(FAILED(hr)){ setError("Creating the DX12 offscreen RTV heap",hr); return false; }
        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc;
        memset(&rtvDesc,0,sizeof(rtvDesc));
        rtvDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        rtvDesc.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
        device->CreateRenderTargetView(target.color.Get(),&rtvDesc,target.rtvHeap->GetCPUDescriptorHandleForHeapStart());

        descriptorDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hr=device->CreateDescriptorHeap(&descriptorDesc,IID_PPV_ARGS(&target.dsvHeap));
        if(FAILED(hr)){ setError("Creating the DX12 offscreen DSV heap",hr); return false; }
        D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc;
        memset(&dsvDesc,0,sizeof(dsvDesc));
        dsvDesc.Format=DXGI_FORMAT_D32_FLOAT;
        dsvDesc.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(target.depth.Get(),&dsvDesc,target.dsvHeap->GetCPUDescriptorHandleForHeapStart());

        target.srvDescriptor=nextTextureDescriptor++;
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc;
        memset(&srvDesc,0,sizeof(srvDesc));
        srvDesc.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        srvDesc.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MostDetailedMip=0;
        srvDesc.Texture2D.MipLevels=1;
        D3D12_CPU_DESCRIPTOR_HANDLE srvHandle=srvHeap->GetCPUDescriptorHandleForHeapStart();
        srvHandle.ptr+=(SIZE_T)target.srvDescriptor*(SIZE_T)srvDescriptorSize;
        device->CreateShaderResourceView(target.color.Get(),&srvDesc,srvHandle);
        if(profilerAvailable) ++profilerFrameStats[frameIndex].descriptorWrites;

        target.colorState=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        target.pendingRelease=false;
        target.canvasModification=-1;
        // Initialize from the current CPU surface so a target can be sampled
        // before its first camera pass without exposing undefined GPU memory.
        if(!uploadCanvasToRenderTarget(canvas,target,0,0)) return false;
        return true;
    }

    void purgePendingRenderTargets(){
        bool hasPending=false;
        for(std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator it=canvasRenderTargets.begin();
            it!=canvasRenderTargets.end();++it) if(it->second.pendingRelease){ hasPending=true; break; }
        if(!hasPending) return;
        if(!waitForGPU()) return;
        for(std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator it=canvasRenderTargets.begin();
            it!=canvasRenderTargets.end();){
            if(it->second.pendingRelease) canvasRenderTargets.erase(it++);
            else ++it;
        }
    }

    void releaseFrameMeshBuffers(UINT index){
        if(index>=GX_DX12_FRAME_COUNT) return;
        std::vector<gxRendererDX12MeshBuffers*> &buffers=frameMeshBuffers[index];
        for(size_t i=0;i<buffers.size();++i) delete buffers[i];
        buffers.clear();
    }

    void releaseRetiredMeshBuffers(UINT index){
        if(index>=GX_DX12_FRAME_COUNT) return;
        std::vector<gxRendererDX12MeshBuffers*> &buffers=frameMeshRetiredBuffers[index];
        for(size_t i=0;i<buffers.size();++i) delete buffers[i];
        buffers.clear();
    }

    void purgeReleasedMeshCaches(UINT index){
        if(index>=GX_DX12_FRAME_COUNT) return;
        for(std::set<unsigned long long>::iterator pending=pendingMeshReleaseIds.begin();
            pending!=pendingMeshReleaseIds.end();){
            const unsigned long long id=*pending;
            std::map<unsigned long long,gxRendererDX12MeshBuffers*>::iterator found=frameMeshCache[index].find(id);
            if(found!=frameMeshCache[index].end()){
                delete found->second;
                frameMeshCache[index].erase(found);
            }
            bool stillReferenced=false;
            for(UINT frame=0;frame<GX_DX12_FRAME_COUNT && !stillReferenced;++frame){
                if(frameMeshCache[frame].find(id)!=frameMeshCache[frame].end()) stillReferenced=true;
                if(!stillReferenced){
                    const std::vector<gxRendererDX12MeshBuffers*> &retired=frameMeshRetiredBuffers[frame];
                    for(size_t i=0;i<retired.size();++i)
                        if(retired[i] && retired[i]->sourceMeshId==id){ stillReferenced=true; break; }
                }
            }
            if(!stillReferenced) pending=pendingMeshReleaseIds.erase(pending);
            else ++pending;
        }
    }

    bool getOrCreateEngineDrawBuffers(const gxMesh &mesh,gxRendererDX12MeshBuffers **outBuffers){
        if(outBuffers) *outBuffers=0;
        if(!outBuffers || frameIndex>=GX_DX12_FRAME_COUNT) return false;
        const unsigned long long id=mesh.getUniqueId();
        const unsigned long revision=mesh.getRevision();
        std::map<unsigned long long,gxRendererDX12MeshBuffers*> &cache=frameMeshCache[frameIndex];
        std::map<unsigned long long,gxRendererDX12MeshBuffers*>::iterator found=cache.find(id);
        if(found!=cache.end() && found->second && found->second->sourceMeshRevision==revision){
            if(profilerAvailable) ++profilerFrameStats[frameIndex].meshCacheHits;
            *outBuffers=found->second;
            return true;
        }
        if(profilerAvailable) ++profilerFrameStats[frameIndex].meshCacheMisses;
        gxRendererDX12MeshBuffers *created=0;
        if(!createEngineDrawBuffers(mesh,&created)) return false;
        created->sourceMeshId=id;
        created->sourceMeshRevision=revision;
        if(found!=cache.end()){
            // A mesh may be edited after an earlier draw in the same command
            // list. Preserve the old version through this frame's fence.
            frameMeshRetiredBuffers[frameIndex].push_back(found->second);
            found->second=created;
        }else cache.insert(std::make_pair(id,created));
        *outBuffers=created;
        return true;
    }

    bool createEngineDrawBuffers(const gxMesh &mesh, gxRendererDX12MeshBuffers **outBuffers){
        if(outBuffers) *outBuffers=0;
        if(!outBuffers || !device || !commandList || !frameOpen || mesh.isLocked()){
            lastError="The DX12 mesh upload requires an open frame and an unlocked mesh.";
            return false;
        }
        const gxMeshVertex *source=mesh.getVertexData();
        const WORD *indices=mesh.getIndexData();
        const int vertexCount=mesh.maxVerts();
        const int indexCount=mesh.getIndexCount();
        if(!source || !indices || vertexCount<=0 || indexCount<=0 || indexCount%3!=0){
            lastError="The gxMesh does not contain valid canonical vertex/index data.";
            return false;
        }

        const UINT64 vertexBytes=(UINT64)vertexCount*sizeof(gxDX12MeshVertex);
        const UINT64 indexBytes=(UINT64)indexCount*sizeof(WORD);
        if(vertexBytes==0 || indexBytes==0 || vertexBytes>UINT_MAX || indexBytes>UINT_MAX){
            lastError="The gxMesh upload size exceeds DirectX 12 buffer-view limits.";
            return false;
        }

        gxRendererDX12MeshBuffers *buffers=new gxRendererDX12MeshBuffers();
        if(!buffers){ lastError="Allocating cached DX12 mesh metadata failed."; return false; }
        buffers->sourceMeshId=mesh.getUniqueId();
        buffers->sourceMeshRevision=mesh.getRevision();

        D3D12_HEAP_PROPERTIES defaultHeap;
        memset(&defaultHeap,0,sizeof(defaultHeap));
        defaultHeap.Type=D3D12_HEAP_TYPE_DEFAULT;
        defaultHeap.CreationNodeMask=1;
        defaultHeap.VisibleNodeMask=1;
        D3D12_HEAP_PROPERTIES uploadHeap;
        memset(&uploadHeap,0,sizeof(uploadHeap));
        uploadHeap.Type=D3D12_HEAP_TYPE_UPLOAD;
        uploadHeap.CreationNodeMask=1;
        uploadHeap.VisibleNodeMask=1;

        D3D12_RESOURCE_DESC desc;
        memset(&desc,0,sizeof(desc));
        desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=vertexBytes;
        desc.Height=1;
        desc.DepthOrArraySize=1;
        desc.MipLevels=1;
        desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        HRESULT hr=device->CreateCommittedResource(&defaultHeap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_COPY_DEST,0,IID_PPV_ARGS(&buffers->vertexBuffer));
        if(FAILED(hr)){
            setError("Creating a default-heap DX12 mesh vertex buffer",hr);
            delete buffers;
            return false;
        }

        ComPtr<ID3D12Resource> vertexUpload;
        hr=device->CreateCommittedResource(&uploadHeap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&vertexUpload));
        if(FAILED(hr)){
            setError("Creating a transient DX12 mesh vertex staging buffer",hr);
            delete buffers;
            return false;
        }
        void *mapped=0;
        D3D12_RANGE readRange={0,0};
        hr=vertexUpload->Map(0,&readRange,&mapped);
        if(FAILED(hr) || !mapped){
            setError("Mapping a transient DX12 mesh vertex staging buffer",FAILED(hr)?hr:E_FAIL);
            delete buffers;
            return false;
        }
        gxDX12MeshVertex *destination=(gxDX12MeshVertex*)mapped;
        for(int i=0;i<vertexCount;++i){
            memcpy(destination[i].position,source[i].coords,sizeof(destination[i].position));
            memcpy(destination[i].normal,source[i].normal,sizeof(destination[i].normal));
            destination[i].texcoord0[0]=source[i].tex_coords[0];
            destination[i].texcoord0[1]=source[i].tex_coords[1];
            destination[i].texcoord1[0]=source[i].tex_coords[2];
            destination[i].texcoord1[1]=source[i].tex_coords[3];
            const unsigned color=source[i].argb;
            destination[i].color[0]=((color>>16)&255)/255.0f;
            destination[i].color[1]=((color>>8)&255)/255.0f;
            destination[i].color[2]=(color&255)/255.0f;
            destination[i].color[3]=((color>>24)&255)/255.0f;
        }
        D3D12_RANGE writtenRange={0,(SIZE_T)vertexBytes};
        vertexUpload->Unmap(0,&writtenRange);

        desc.Width=indexBytes;
        hr=device->CreateCommittedResource(&defaultHeap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_COPY_DEST,0,IID_PPV_ARGS(&buffers->indexBuffer));
        if(FAILED(hr)){
            setError("Creating a default-heap DX12 mesh index buffer",hr);
            delete buffers;
            return false;
        }
        ComPtr<ID3D12Resource> indexUpload;
        hr=device->CreateCommittedResource(&uploadHeap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&indexUpload));
        if(FAILED(hr)){
            setError("Creating a transient DX12 mesh index staging buffer",hr);
            delete buffers;
            return false;
        }
        mapped=0;
        hr=indexUpload->Map(0,&readRange,&mapped);
        if(FAILED(hr) || !mapped){
            setError("Mapping a transient DX12 mesh index staging buffer",FAILED(hr)?hr:E_FAIL);
            delete buffers;
            return false;
        }
        memcpy(mapped,indices,(size_t)indexBytes);
        writtenRange.End=(SIZE_T)indexBytes;
        indexUpload->Unmap(0,&writtenRange);

        // Copies are recorded once for this mesh revision and this frame slot.
        // The default-heap buffers are then reused by every camera/draw in later
        // frames; staging resources live until the current slot's fence passes.
        commandList->CopyBufferRegion(buffers->vertexBuffer.Get(),0,vertexUpload.Get(),0,vertexBytes);
        commandList->CopyBufferRegion(buffers->indexBuffer.Get(),0,indexUpload.Get(),0,indexBytes);
        D3D12_RESOURCE_BARRIER barriers[2];
        memset(barriers,0,sizeof(barriers));
        barriers[0].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[0].Transition.pResource=buffers->vertexBuffer.Get();
        barriers[0].Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
        barriers[0].Transition.StateAfter=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        barriers[0].Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[1].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[1].Transition.pResource=buffers->indexBuffer.Get();
        barriers[1].Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
        barriers[1].Transition.StateAfter=D3D12_RESOURCE_STATE_INDEX_BUFFER;
        barriers[1].Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        recordResourceBarrier(2,barriers);
        frameDynamicResources[frameIndex].push_back(vertexUpload);
        frameDynamicResources[frameIndex].push_back(indexUpload);

        buffers->vertexView.BufferLocation=buffers->vertexBuffer->GetGPUVirtualAddress();
        buffers->vertexView.SizeInBytes=(UINT)vertexBytes;
        buffers->vertexView.StrideInBytes=sizeof(gxDX12MeshVertex);
        buffers->indexView.BufferLocation=buffers->indexBuffer->GetGPUVirtualAddress();
        buffers->indexView.SizeInBytes=(UINT)indexBytes;
        buffers->indexView.Format=DXGI_FORMAT_R16_UINT;
        buffers->vertexCount=(UINT)vertexCount;
        buffers->indexCount=(UINT)indexCount;
        *outBuffers=buffers;
        return true;
    }

    bool createTransient2DTexture(gxCanvas *canvas,UINT *descriptor2D,UINT *descriptorCube){
        if(descriptor2D) *descriptor2D=0;
        if(descriptorCube) *descriptorCube=1;
        if(!canvas || !descriptor2D || !descriptorCube || !device || !commandList ||
           !srvHeap || !frameOpen || frameIndex>=GX_DX12_FRAME_COUNT){
            lastError="DX12 transient 2D texture snapshot received an invalid renderer state.";
            return false;
        }

        const UINT arenaEnd=GX_DX12_TRANSIENT_DESCRIPTOR_BASE+
            (frameIndex+1)*GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME;
        const int width=canvas->getWidth();
        const int height=canvas->getHeight();
        if(width<=0 || height<=0 || width>16384 || height>16384 ||
           canvas->getFlags()&(gxCanvas::CANVAS_TEX_CUBE|gxCanvas::CANVAS_TEX_SPHERE)){
            lastError="A transient DX12 2D texture snapshot requires a valid non-cubemap canvas.";
            return false;
        }

        const unsigned long long canvasId=canvas->getUniqueId();
        const int modification=canvas->getModify();
        const int canvasFlags=canvas->getFlags();
        std::vector<gxDX12TransientTextureEntry> &snapshots=frameTransientTextures[frameIndex];
        for(size_t i=0;i<snapshots.size();++i){
            const gxDX12TransientTextureEntry &snapshot=snapshots[i];
            if(snapshot.canvasId==canvasId && snapshot.modification==modification &&
               snapshot.width==width && snapshot.height==height && snapshot.flags==canvasFlags){
                if(profilerAvailable) ++profilerFrameStats[frameIndex].textureCacheHits;
                *descriptor2D=snapshot.descriptorIndex;
                *descriptorCube=1;
                return true;
            }
        }
        if(profilerAvailable) ++profilerFrameStats[frameIndex].textureCacheMisses;
        if(transientTextureDescriptorCursor[frameIndex]>=arenaEnd){
            lastError="The DX12 per-frame 2D texture snapshot descriptor arena is full.";
            return false;
        }

        const UINT64 pixelBytes=(UINT64)width*(UINT64)height*4u;
        if(pixelBytes==0 || pixelBytes>512u*1024u*1024u || pixelBytes>(UINT64)SIZE_MAX){
            lastError="The transient DX12 2D texture exceeds the 512 MiB snapshot limit.";
            return false;
        }
        std::vector<unsigned char> pixels((size_t)pixelBytes);
        if(!canvas->copyPixelsRGBA8(&pixels[0],width*4)){
            lastError="Reading a mutable gxCanvas for its transient DX12 2D snapshot failed.";
            return false;
        }

        D3D12_RESOURCE_DESC textureDesc;
        memset(&textureDesc,0,sizeof(textureDesc));
        textureDesc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        textureDesc.Width=(UINT64)width;
        textureDesc.Height=(UINT)height;
        textureDesc.DepthOrArraySize=1;
        textureDesc.MipLevels=1;
        textureDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        textureDesc.SampleDesc.Count=1;
        textureDesc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;

        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
        UINT rowCount=0;
        UINT64 rowSize=0,totalBytes=0;
        memset(&footprint,0,sizeof(footprint));
        device->GetCopyableFootprints(&textureDesc,0,1,0,&footprint,&rowCount,&rowSize,&totalBytes);
        if(!totalBytes || rowCount<(UINT)height || rowSize<(UINT64)width*4u || totalBytes>(UINT64)SIZE_MAX){
            lastError="The transient DX12 2D texture upload footprint is invalid.";
            return false;
        }

        D3D12_HEAP_PROPERTIES defaultHeap;
        memset(&defaultHeap,0,sizeof(defaultHeap));
        defaultHeap.Type=D3D12_HEAP_TYPE_DEFAULT;
        defaultHeap.CreationNodeMask=1;
        defaultHeap.VisibleNodeMask=1;
        ComPtr<ID3D12Resource> textureResource;
        HRESULT hr=device->CreateCommittedResource(&defaultHeap,D3D12_HEAP_FLAG_NONE,&textureDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,0,IID_PPV_ARGS(&textureResource));
        if(FAILED(hr)){ setError("Creating a transient DX12 2D texture snapshot",hr); return false; }

        D3D12_HEAP_PROPERTIES uploadHeap;
        memset(&uploadHeap,0,sizeof(uploadHeap));
        uploadHeap.Type=D3D12_HEAP_TYPE_UPLOAD;
        uploadHeap.CreationNodeMask=1;
        uploadHeap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC uploadDesc;
        memset(&uploadDesc,0,sizeof(uploadDesc));
        uploadDesc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        uploadDesc.Width=totalBytes;
        uploadDesc.Height=1;
        uploadDesc.DepthOrArraySize=1;
        uploadDesc.MipLevels=1;
        uploadDesc.SampleDesc.Count=1;
        uploadDesc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> uploadResource;
        hr=device->CreateCommittedResource(&uploadHeap,D3D12_HEAP_FLAG_NONE,&uploadDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&uploadResource));
        if(FAILED(hr)){ setError("Creating a transient DX12 2D texture upload buffer",hr); return false; }

        void *mapped=0;
        D3D12_RANGE readRange={0,0};
        hr=uploadResource->Map(0,&readRange,&mapped);
        if(FAILED(hr) || !mapped){ setError("Mapping a transient DX12 2D texture upload buffer",FAILED(hr)?hr:E_FAIL); return false; }
        unsigned char *destination=(unsigned char*)mapped+footprint.Offset;
        for(UINT row=0;row<(UINT)height;++row){
            memcpy(destination+(size_t)row*footprint.Footprint.RowPitch,
                   &pixels[(size_t)row*(size_t)width*4u],(size_t)width*4u);
        }
        D3D12_RANGE writtenRange={0,(SIZE_T)totalBytes};
        uploadResource->Unmap(0,&writtenRange);

        D3D12_TEXTURE_COPY_LOCATION destinationLocation;
        memset(&destinationLocation,0,sizeof(destinationLocation));
        destinationLocation.pResource=textureResource.Get();
        destinationLocation.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destinationLocation.SubresourceIndex=0;
        D3D12_TEXTURE_COPY_LOCATION sourceLocation;
        memset(&sourceLocation,0,sizeof(sourceLocation));
        sourceLocation.pResource=uploadResource.Get();
        sourceLocation.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        sourceLocation.PlacedFootprint=footprint;
        commandList->CopyTextureRegion(&destinationLocation,0,0,0,&sourceLocation,0);

        D3D12_RESOURCE_BARRIER barrier;
        memset(&barrier,0,sizeof(barrier));
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource=textureResource.Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        recordResourceBarrier(1,&barrier);

        const UINT descriptor=transientTextureDescriptorCursor[frameIndex]++;
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc;
        memset(&srvDesc,0,sizeof(srvDesc));
        srvDesc.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        srvDesc.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MostDetailedMip=0;
        srvDesc.Texture2D.MipLevels=1;
        D3D12_CPU_DESCRIPTOR_HANDLE handle=srvHeap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr+=(SIZE_T)descriptor*(SIZE_T)srvDescriptorSize;
        device->CreateShaderResourceView(textureResource.Get(),&srvDesc,handle);
        if(profilerAvailable) ++profilerFrameStats[frameIndex].descriptorWrites;

        // The SRV, texture and upload allocation remain unique to this draw
        // until this frame slot's fence has completed.
        frameTextureUploads[frameIndex].push_back(uploadResource);
        frameDynamicResources[frameIndex].push_back(textureResource);
        gxDX12TransientTextureEntry snapshot;
        snapshot.canvasId=canvasId;
        snapshot.modification=modification;
        snapshot.width=width;
        snapshot.height=height;
        snapshot.flags=canvasFlags;
        snapshot.descriptorIndex=descriptor;
        snapshots.push_back(snapshot);
        *descriptor2D=descriptor;
        *descriptorCube=1;
        return true;
    }

    bool ensureTexture(gxCanvas *canvas,UINT *descriptor2D,UINT *descriptorCube,bool allowTransient2DSnapshot=false){
        if(descriptor2D) *descriptor2D=0;
        if(descriptorCube) *descriptorCube=1;
        if(!canvas) return descriptor2D && descriptorCube;
        if(!descriptor2D || !descriptorCube || !device || !commandList || !srvHeap || !frameOpen){
            lastError="DX12 texture upload requires an active frame and valid output descriptors.";
            return false;
        }
        const int canvasFlags=canvas->getFlags();
        const bool isCube=(canvasFlags & gxCanvas::CANVAS_TEX_CUBE)!=0;
        const bool isSphere=(canvasFlags & gxCanvas::CANVAS_TEX_SPHERE)!=0;
        if(isCube && isSphere){ lastError="A gxCanvas cannot be both a cube map and a sphere map."; return false; }
        const int width=canvas->getWidth();
        const int height=canvas->getHeight();
        if(width<=0 || height<=0 || width>16384 || height>16384 || (isCube && width!=height)){
            lastError="The gxCanvas dimensions are invalid for the requested DX12 texture type.";
            return false;
        }
        UINT mipLevels=1;
        if(canvasFlags & gxCanvas::CANVAS_TEX_MIPMAP){
            UINT largest=(UINT)((width>height)?width:height);
            while(largest>1){ largest>>=1; ++mipLevels; }
        }
        const int cubeMode=isCube ? canvas->cubeMode() : 0;
        const unsigned long long canvasId=canvas->getUniqueId();
        std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator renderTarget=canvasRenderTargets.find(canvasId);
        if(renderTarget!=canvasRenderTargets.end()){
            gxDX12CanvasRenderTarget &target=renderTarget->second;
            if(target.pendingRelease){ lastError="The requested DX12 render-target canvas is pending release."; return false; }
            if(activeRenderTargetId==canvasId){
                lastError="A DX12 canvas cannot be sampled while it is bound as the active render target.";
                return false;
            }
            if(target.colorState!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE){
                lastError="The DX12 render target is not in shader-resource state before texture sampling.";
                return false;
            }
            if(target.canvasModification!=canvas->getModify() &&
               !uploadCanvasToRenderTarget(canvas,target,0,0)) return false;
            if(profilerAvailable) ++profilerFrameStats[frameIndex].textureCacheHits;
            *descriptor2D=target.srvDescriptor;
            *descriptorCube=1;
            return true;
        }
        std::map<unsigned long long,gxDX12TextureEntry>::iterator found=textureCache.find(canvasId);
        if(found==textureCache.end()){
            if(nextTextureDescriptor+4>GX_DX12_PERSISTENT_DESCRIPTOR_LIMIT){
                lastError="The DX12 texture descriptor cache is full (511 unique canvases).";
                return false;
            }
            gxDX12TextureEntry entry;
            for(UINT frame=0;frame<GX_DX12_FRAME_COUNT;++frame){
                entry.descriptorIndex[frame][0]=nextTextureDescriptor++;
                entry.descriptorIndex[frame][1]=nextTextureDescriptor++;
            }
            found=textureCache.insert(std::make_pair(canvasId,entry)).first;
        }
        gxDX12TextureEntry &entry=found->second;
        const UINT frame=frameIndex;
        gxDX12TextureFrame &frameTexture=entry.frames[frame];
        const int modification=canvas->getModify();
        if(frameTexture.resource && frameTexture.modification==modification &&
           frameTexture.width==width && frameTexture.height==height && frameTexture.flags==canvasFlags &&
           frameTexture.cubeMode==cubeMode && frameTexture.mipLevels==mipLevels){
            if(profilerAvailable) ++profilerFrameStats[frameIndex].textureCacheHits;
            frameTexture.usedThisFrame=true;
            *descriptor2D=entry.descriptorIndex[frame][0];
            *descriptorCube=entry.descriptorIndex[frame][1];
            return true;
        }
        // Never replace a descriptor/resource after a draw in this command list
        // may already have captured it. Defer an in-frame texture mutation until
        // this swap-chain frame slot is reused after its fence has completed.
        if(frameTexture.resource && frameTexture.usedThisFrame){
            // A mutable CPU canvas (notably gxFont's reused text scratch
            // canvas) may change between 2D draws in one frame. Its previous
            // SRV must remain immutable for the earlier queued draw, so take
            // a frame-owned snapshot instead of sampling stale glyph pixels.
            if(allowTransient2DSnapshot && !isCube && !isSphere)
                return createTransient2DTexture(canvas,descriptor2D,descriptorCube);
            *descriptor2D=entry.descriptorIndex[frame][0];
            *descriptorCube=entry.descriptorIndex[frame][1];
            return true;
        }

        if(profilerAvailable)
            ++profilerFrameStats[frameIndex].textureCacheMisses;
        const UINT arraySize=isCube ? 6u : 1u;
        const UINT64 baseTextureBytes=(UINT64)width*(UINT64)height*4u;
        if(baseTextureBytes==0 || baseTextureBytes>(UINT64)512u*1024u*1024u ||
           baseTextureBytes*arraySize>(UINT64)512u*1024u*1024u){
            lastError="The complete DX12 texture or cube-map upload exceeds the 512 MiB staging limit.";
            return false;
        }
        const UINT subresourceCount=arraySize*mipLevels;
        std::vector<gxDX12MipLevel> chains[6];
        const int cubeFaceMap[6]={2,0,4,5,1,3}; // D3D12 +X,-X,+Y,-Y,+Z,-Z to gxCanvas face order.
        const int originalCubeFace=isCube ? canvas->getCubeFace() : 0;
        for(UINT face=0;face<arraySize;++face){
            if(isCube && !canvas->setCubeFace(cubeFaceMap[face])){
                canvas->setCubeFace(originalCubeFace);
                lastError="The gxCanvas cube map is missing one or more DirectDraw cube faces.";
                return false;
            }
            const UINT64 baseBytes=(UINT64)width*(UINT64)height*4u;
            if(baseBytes==0 || baseBytes>(UINT64)512u*1024u*1024u || baseBytes>(UINT64)((size_t)-1)){
                if(isCube) canvas->setCubeFace(originalCubeFace);
                lastError="The gxCanvas texture face exceeds the 512 MiB DX12 upload limit.";
                return false;
            }
            std::vector<unsigned char> pixels((size_t)baseBytes);
            if(!canvas->copyPixelsRGBA8(&pixels[0],width*4)){
                if(isCube) canvas->setCubeFace(originalCubeFace);
                lastError="Locking or converting a gxCanvas texture face for DX12 failed.";
                return false;
            }
            gxDX12BuildMipChain(&pixels[0],(UINT)width,(UINT)height,
                (canvasFlags & gxCanvas::CANVAS_TEX_MIPMAP)!=0,chains[face]);
            if(chains[face].size()!=mipLevels){
                if(isCube) canvas->setCubeFace(originalCubeFace);
                lastError="Generating the DX12 CPU mip chain returned an unexpected mip count.";
                return false;
            }
        }
        if(isCube) canvas->setCubeFace(originalCubeFace);

        D3D12_RESOURCE_DESC textureDesc;
        memset(&textureDesc,0,sizeof(textureDesc));
        textureDesc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        textureDesc.Width=(UINT64)width;
        textureDesc.Height=(UINT)height;
        textureDesc.DepthOrArraySize=(UINT16)arraySize;
        textureDesc.MipLevels=(UINT16)mipLevels;
        textureDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        textureDesc.SampleDesc.Count=1;
        textureDesc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;

        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(subresourceCount);
        std::vector<UINT> numRows(subresourceCount);
        std::vector<UINT64> rowSizes(subresourceCount);
        UINT64 totalBytes=0;
        device->GetCopyableFootprints(&textureDesc,0,subresourceCount,0,&footprints[0],&numRows[0],&rowSizes[0],&totalBytes);
        if(totalBytes==0 || totalBytes>UINT_MAX){ lastError="The DX12 texture upload footprint is invalid or too large."; return false; }

        D3D12_HEAP_PROPERTIES defaultHeap;
        memset(&defaultHeap,0,sizeof(defaultHeap));
        defaultHeap.Type=D3D12_HEAP_TYPE_DEFAULT;
        defaultHeap.CreationNodeMask=1;
        defaultHeap.VisibleNodeMask=1;
        ComPtr<ID3D12Resource> textureResource;
        HRESULT hr=device->CreateCommittedResource(&defaultHeap,D3D12_HEAP_FLAG_NONE,&textureDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,0,IID_PPV_ARGS(&textureResource));
        if(FAILED(hr)){ setError("Creating the DX12 sampled texture resource",hr); return false; }

        D3D12_HEAP_PROPERTIES uploadHeap;
        memset(&uploadHeap,0,sizeof(uploadHeap));
        uploadHeap.Type=D3D12_HEAP_TYPE_UPLOAD;
        uploadHeap.CreationNodeMask=1;
        uploadHeap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC uploadDesc;
        memset(&uploadDesc,0,sizeof(uploadDesc));
        uploadDesc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        uploadDesc.Width=totalBytes;
        uploadDesc.Height=1;
        uploadDesc.DepthOrArraySize=1;
        uploadDesc.MipLevels=1;
        uploadDesc.SampleDesc.Count=1;
        uploadDesc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> uploadResource;
        hr=device->CreateCommittedResource(&uploadHeap,D3D12_HEAP_FLAG_NONE,&uploadDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&uploadResource));
        if(FAILED(hr)){ setError("Creating the DX12 sampled texture upload buffer",hr); return false; }

        void *mapped=0;
        D3D12_RANGE readRange={0,0};
        hr=uploadResource->Map(0,&readRange,&mapped);
        if(FAILED(hr) || !mapped){ setError("Mapping the DX12 sampled texture upload buffer",FAILED(hr)?hr:E_FAIL); return false; }
        for(UINT face=0;face<arraySize;++face){
            for(UINT mip=0;mip<mipLevels;++mip){
                const UINT subresource=face*mipLevels+mip;
                unsigned char *destination=(unsigned char*)mapped+footprints[subresource].Offset;
                const gxDX12MipLevel &source=chains[face][mip];
                for(UINT row=0;row<numRows[subresource];++row){
                    memcpy(destination+(size_t)row*footprints[subresource].Footprint.RowPitch,
                           &source.pixels[(size_t)row*(size_t)source.width*4u],(size_t)rowSizes[subresource]);
                }
            }
        }
        D3D12_RANGE writtenRange={0,(SIZE_T)totalBytes};
        uploadResource->Unmap(0,&writtenRange);

        for(UINT subresource=0;subresource<subresourceCount;++subresource){
            D3D12_TEXTURE_COPY_LOCATION destinationLocation;
            memset(&destinationLocation,0,sizeof(destinationLocation));
            destinationLocation.pResource=textureResource.Get();
            destinationLocation.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destinationLocation.SubresourceIndex=subresource;
            D3D12_TEXTURE_COPY_LOCATION sourceLocation;
            memset(&sourceLocation,0,sizeof(sourceLocation));
            sourceLocation.pResource=uploadResource.Get();
            sourceLocation.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            sourceLocation.PlacedFootprint=footprints[subresource];
            commandList->CopyTextureRegion(&destinationLocation,0,0,0,&sourceLocation,0);
        }
        D3D12_RESOURCE_BARRIER barrier;
        memset(&barrier,0,sizeof(barrier));
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource=textureResource.Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        recordResourceBarrier(1,&barrier);

        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc;
        memset(&srvDesc,0,sizeof(srvDesc));
        srvDesc.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu=srvHeap->GetCPUDescriptorHandleForHeapStart();
        if(isCube){
            D3D12_SHADER_RESOURCE_VIEW_DESC null2D;
            memset(&null2D,0,sizeof(null2D));
            null2D.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            null2D.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
            null2D.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            null2D.Texture2D.MipLevels=1;
            cpu.ptr+=(SIZE_T)entry.descriptorIndex[frame][0]*(SIZE_T)srvDescriptorSize;
            device->CreateShaderResourceView(0,&null2D,cpu);
            srvDesc.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBE;
            srvDesc.TextureCube.MostDetailedMip=0;
            srvDesc.TextureCube.MipLevels=mipLevels;
            cpu=srvHeap->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr+=(SIZE_T)entry.descriptorIndex[frame][1]*(SIZE_T)srvDescriptorSize;
            device->CreateShaderResourceView(textureResource.Get(),&srvDesc,cpu);
        }else{
            srvDesc.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MostDetailedMip=0;
            srvDesc.Texture2D.MipLevels=mipLevels;
            cpu.ptr+=(SIZE_T)entry.descriptorIndex[frame][0]*(SIZE_T)srvDescriptorSize;
            device->CreateShaderResourceView(textureResource.Get(),&srvDesc,cpu);
            D3D12_SHADER_RESOURCE_VIEW_DESC nullCube;
            memset(&nullCube,0,sizeof(nullCube));
            nullCube.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            nullCube.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
            nullCube.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBE;
            nullCube.TextureCube.MipLevels=1;
            cpu=srvHeap->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr+=(SIZE_T)entry.descriptorIndex[frame][1]*(SIZE_T)srvDescriptorSize;
            device->CreateShaderResourceView(0,&nullCube,cpu);
        }

        if(profilerAvailable) profilerFrameStats[frameIndex].descriptorWrites+=2;
        frameTexture.resource=textureResource;
        frameTexture.modification=modification;
        frameTexture.width=width;
        frameTexture.height=height;
        frameTexture.flags=canvasFlags;
        frameTexture.cubeMode=cubeMode;
        frameTexture.mipLevels=mipLevels;
        frameTexture.usedThisFrame=true;
        frameTextureUploads[frame].push_back(uploadResource);
        *descriptor2D=entry.descriptorIndex[frame][0];
        *descriptorCube=entry.descriptorIndex[frame][1];
        return true;
    }

    int getSamplerIndex(int flags) const{
        int filter=2; // default linear min/mag/mip filtering
        if(flags & (gxCanvas::CANVAS_TEX_POINT|gxCanvas::CANVAS_TEX_NOFILTER)) filter=0;
        else if(flags & gxCanvas::CANVAS_TEX_BILINEAR) filter=1;
        else if(flags & gxCanvas::CANVAS_TEX_ANISOTROPIC) filter=3;
        const int address=((flags & gxCanvas::CANVAS_TEX_CLAMPU)?1:0) |
                          ((flags & gxCanvas::CANVAS_TEX_CLAMPV)?2:0);
        return filter*4+address;
    }

    bool createDepthBuffer(){
        if(!device || width == 0 || height == 0) return false;

        if(!dsvHeap){
            D3D12_DESCRIPTOR_HEAP_DESC heapDesc;
            memset(&heapDesc, 0, sizeof(heapDesc));
            // Slot 0 is the display depth view; slots 1..3 hold the cascade maps.
            heapDesc.NumDescriptors = 4;
            heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
            HRESULT result = device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&dsvHeap));
            if(FAILED(result)){
                setError("Creating the DirectX 12 depth-stencil descriptor heap", result);
                return false;
            }
            dsvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        }

        D3D12_HEAP_PROPERTIES heapProperties;
        memset(&heapProperties, 0, sizeof(heapProperties));
        heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
        heapProperties.CreationNodeMask = 1;
        heapProperties.VisibleNodeMask = 1;

        D3D12_RESOURCE_DESC depthDesc;
        memset(&depthDesc, 0, sizeof(depthDesc));
        depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        depthDesc.Alignment = 0;
        depthDesc.Width = width;
        depthDesc.Height = height;
        depthDesc.DepthOrArraySize = 1;
        depthDesc.MipLevels = 1;
        depthDesc.Format = DXGI_FORMAT_R32_TYPELESS;
        depthDesc.SampleDesc.Count = 1;
        depthDesc.SampleDesc.Quality = 0;
        depthDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_CLEAR_VALUE clearValue;
        memset(&clearValue, 0, sizeof(clearValue));
        clearValue.Format = DXGI_FORMAT_D32_FLOAT;
        clearValue.DepthStencil.Depth = 1.0f;
        clearValue.DepthStencil.Stencil = 0;

        HRESULT result = device->CreateCommittedResource(
            &heapProperties, D3D12_HEAP_FLAG_NONE, &depthDesc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearValue,
            IID_PPV_ARGS(&depthBuffer));
        if(FAILED(result)){
            setError("Creating the DirectX 12 depth buffer", result);
            return false;
        }

        D3D12_DEPTH_STENCIL_VIEW_DESC viewDesc;
        memset(&viewDesc, 0, sizeof(viewDesc));
        viewDesc.Format = DXGI_FORMAT_D32_FLOAT;
        viewDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        viewDesc.Flags = D3D12_DSV_FLAG_NONE;
        viewDesc.Texture2D.MipSlice = 0;
        device->CreateDepthStencilView(
            depthBuffer.Get(), &viewDesc, dsvHeap->GetCPUDescriptorHandleForHeapStart());
        depthState=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        return true;
    }

    bool createShadowResources(){
        if(!device || !srvHeap || !dsvHeap || !meshRootSignature) return false;
        const UINT mapSize=1024;
        D3D12_HEAP_PROPERTIES heap;
        memset(&heap,0,sizeof(heap));
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=1;
        heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc;
        memset(&desc,0,sizeof(desc));
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=mapSize;
        desc.Height=mapSize;
        desc.DepthOrArraySize=3;
        desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R32_TYPELESS;
        desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE clear;
        memset(&clear,0,sizeof(clear));
        clear.Format=DXGI_FORMAT_D32_FLOAT;
        clear.DepthStencil.Depth=1.0f;
        HRESULT hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,&clear,IID_PPV_ARGS(&shadowMap));
        if(FAILED(hr)){ setError("Creating the cascaded directional shadow map",hr); return false; }
        for(UINT cascade=0;cascade<3;++cascade){
            D3D12_DEPTH_STENCIL_VIEW_DESC dsv;
            memset(&dsv,0,sizeof(dsv));
            dsv.Format=DXGI_FORMAT_D32_FLOAT;
            dsv.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
            dsv.Texture2DArray.MipSlice=0;
            dsv.Texture2DArray.FirstArraySlice=cascade;
            dsv.Texture2DArray.ArraySize=1;
            D3D12_CPU_DESCRIPTOR_HANDLE handle=dsvHeap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr+=(SIZE_T)(cascade+1u)*(SIZE_T)dsvDescriptorSize;
            device->CreateDepthStencilView(shadowMap.Get(),&dsv,handle);
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC srv;
        memset(&srv,0,sizeof(srv));
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Format=DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        srv.Texture2DArray.MostDetailedMip=0;
        srv.Texture2DArray.MipLevels=1;
        srv.Texture2DArray.FirstArraySlice=0;
        srv.Texture2DArray.ArraySize=3;
        srv.Texture2DArray.PlaneSlice=0;
        srv.Texture2DArray.ResourceMinLODClamp=0.0f;
        D3D12_CPU_DESCRIPTOR_HANDLE srvHandle=srvHeap->GetCPUDescriptorHandleForHeapStart();
        srvHandle.ptr+=(SIZE_T)GX_DX12_SHADOW_DESCRIPTOR_INDEX*(SIZE_T)srvDescriptorSize;
        device->CreateShaderResourceView(shadowMap.Get(),&srv,srvHandle);

        ComPtr<ID3DBlob> vertexShader,pixelShader,errors;
        hr=D3DCompile(gxDX12MeshShader,sizeof(gxDX12MeshShader)-1,"BlitzDX_Shadow.hlsl",
            0,0,"VSShadow","vs_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&vertexShader,&errors);
        if(FAILED(hr)){
            if(errors && errors->GetBufferPointer()){
                lastError="Compiling the directional shadow vertex shader failed: ";
                lastError.append((const char*)errors->GetBufferPointer(),errors->GetBufferSize());
            }else setError("Compiling the directional shadow vertex shader",hr);
            return false;
        }
        errors.Reset();
        hr=D3DCompile(gxDX12MeshShader,sizeof(gxDX12MeshShader)-1,"BlitzDX_Shadow.hlsl",
            0,0,"PSShadow","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&pixelShader,&errors);
        if(FAILED(hr)){
            if(errors && errors->GetBufferPointer()){
                lastError="Compiling the directional shadow pixel shader failed: ";
                lastError.append((const char*)errors->GetBufferPointer(),errors->GetBufferSize());
            }else setError("Compiling the directional shadow pixel shader",hr);
            return false;
        }
        D3D12_INPUT_ELEMENT_DESC input[5];
        memset(input,0,sizeof(input));
        input[0].SemanticName="POSITION"; input[0].Format=DXGI_FORMAT_R32G32B32_FLOAT; input[0].AlignedByteOffset=0;
        input[1].SemanticName="COLOR"; input[1].Format=DXGI_FORMAT_R32G32B32A32_FLOAT; input[1].AlignedByteOffset=12;
        input[2].SemanticName="NORMAL"; input[2].Format=DXGI_FORMAT_R32G32B32_FLOAT; input[2].AlignedByteOffset=28;
        input[3].SemanticName="TEXCOORD"; input[3].Format=DXGI_FORMAT_R32G32_FLOAT; input[3].AlignedByteOffset=40;
        input[4].SemanticName="TEXCOORD"; input[4].SemanticIndex=1; input[4].Format=DXGI_FORMAT_R32G32_FLOAT; input[4].AlignedByteOffset=48;
        for(int i=0;i<5;++i) input[i].InputSlotClass=D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso;
        memset(&pso,0,sizeof(pso));
        pso.pRootSignature=meshRootSignature.Get();
        pso.VS.pShaderBytecode=vertexShader->GetBufferPointer(); pso.VS.BytecodeLength=vertexShader->GetBufferSize();
        pso.PS.pShaderBytecode=pixelShader->GetBufferPointer(); pso.PS.BytecodeLength=pixelShader->GetBufferSize();
        pso.SampleMask=UINT_MAX;
        pso.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode=D3D12_CULL_MODE_BACK;
        pso.RasterizerState.DepthBias=1000;
        pso.RasterizerState.DepthBiasClamp=0.01f;
        pso.RasterizerState.SlopeScaledDepthBias=1.5f;
        pso.RasterizerState.DepthClipEnable=TRUE;
        pso.DepthStencilState.DepthEnable=TRUE;
        pso.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        pso.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
        pso.InputLayout.pInputElementDescs=input;
        pso.InputLayout.NumElements=5;
        pso.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets=0;
        pso.DSVFormat=DXGI_FORMAT_D32_FLOAT;
        pso.SampleDesc.Count=1;
        hr=device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&shadowPipelineState));
        if(FAILED(hr)){ setError("Creating the cascaded directional shadow pipeline state",hr); return false; }
        shadowMapState=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        return true;
    }

    bool createDrawConstantsBuffer(const gxDX12DrawConstants &constants,ComPtr<ID3D12Resource> &output){
        if(!device) return false;
        const UINT64 byteWidth=((UINT64)sizeof(constants)+255ULL)&~255ULL;
        D3D12_HEAP_PROPERTIES heap;
        memset(&heap,0,sizeof(heap));
        heap.Type=D3D12_HEAP_TYPE_UPLOAD;
        heap.CreationNodeMask=1;
        heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc;
        memset(&desc,0,sizeof(desc));
        desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=byteWidth;
        desc.Height=1;
        desc.DepthOrArraySize=1;
        desc.MipLevels=1;
        desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        HRESULT hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&output));
        if(FAILED(hr)){ setError("Creating the per-draw DX12 lighting constant buffer",hr); return false; }
        void *mapped=0;
        D3D12_RANGE readRange={0,0};
        hr=output->Map(0,&readRange,&mapped);
        if(FAILED(hr) || !mapped){ setError("Mapping the per-draw DX12 lighting constant buffer",FAILED(hr)?hr:E_FAIL); return false; }
        memcpy(mapped,&constants,sizeof(constants));
        if(byteWidth>sizeof(constants)) memset((unsigned char*)mapped+sizeof(constants),0,(size_t)(byteWidth-sizeof(constants)));
        D3D12_RANGE writtenRange={0,(SIZE_T)byteWidth};
        output->Unmap(0,&writtenRange);
        return true;
    }

    void resetGraphicsStateCache(){
        graphicsBindingsInitialized=false;
        boundPipelineState=0;
        for(int stage=0;stage<8;++stage){ boundTexture2D[stage]=UINT_MAX; boundTextureCube[stage]=UINT_MAX; }
    }

    void ensureGraphicsBindings(){
        if(graphicsBindingsInitialized || !commandList || !srvHeap || !meshRootSignature) return;
        ID3D12DescriptorHeap *heaps[1]={srvHeap.Get()};
        commandList->SetDescriptorHeaps(1,heaps);
        commandList->SetGraphicsRootSignature(meshRootSignature.Get());
        graphicsBindingsInitialized=true;
        boundPipelineState=0;
        for(int stage=0;stage<8;++stage){ boundTexture2D[stage]=UINT_MAX; boundTextureCube[stage]=UINT_MAX; }
        D3D12_GPU_DESCRIPTOR_HANDLE shadowHandle=srvHeap->GetGPUDescriptorHandleForHeapStart();
        shadowHandle.ptr+=(UINT64)GX_DX12_SHADOW_DESCRIPTOR_INDEX*(UINT64)srvDescriptorSize;
        commandList->SetGraphicsRootDescriptorTable(17,shadowHandle);
    }

    void bindTextureTables(const UINT *texture2D,const UINT *textureCube){
        if(!texture2D || !textureCube || !srvHeap) return;
        ensureGraphicsBindings();
        for(int stage=0;stage<8;++stage){
            if(boundTexture2D[stage]!=texture2D[stage]){
                D3D12_GPU_DESCRIPTOR_HANDLE handle=srvHeap->GetGPUDescriptorHandleForHeapStart();
                handle.ptr+=(UINT64)texture2D[stage]*(UINT64)srvDescriptorSize;
                commandList->SetGraphicsRootDescriptorTable(1+stage*2,handle);
                boundTexture2D[stage]=texture2D[stage];
            }
            if(boundTextureCube[stage]!=textureCube[stage]){
                D3D12_GPU_DESCRIPTOR_HANDLE handle=srvHeap->GetGPUDescriptorHandleForHeapStart();
                handle.ptr+=(UINT64)textureCube[stage]*(UINT64)srvDescriptorSize;
                commandList->SetGraphicsRootDescriptorTable(2+stage*2,handle);
                boundTextureCube[stage]=textureCube[stage];
            }
        }
    }

    void bindPipeline(ID3D12PipelineState *pipeline){
        if(!pipeline) return;
        if(boundPipelineState!=pipeline){
            commandList->SetPipelineState(pipeline);
            boundPipelineState=pipeline;
            if(profilerAvailable && frameIndex<GX_DX12_FRAME_COUNT)
                ++profilerFrameStats[frameIndex].pipelineBinds;
        }else if(profilerAvailable && frameIndex<GX_DX12_FRAME_COUNT){
            ++profilerFrameStats[frameIndex].pipelineCacheSkips;
        }
    }

    bool createFrameUploadArenas(){
        // A three-cascade shadow pass replays opaque geometry three times,
        // then records the color pass. Keep enough room for larger scenes.
        const UINT64 arenaBytes=32ULL*1024ULL*1024ULL;
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i){
            gxDX12FrameUploadArena &arena=frameUploadArenas[i];
            D3D12_HEAP_PROPERTIES heap;
            memset(&heap,0,sizeof(heap));
            heap.Type=D3D12_HEAP_TYPE_UPLOAD;
            heap.CreationNodeMask=1;
            heap.VisibleNodeMask=1;
            D3D12_RESOURCE_DESC desc;
            memset(&desc,0,sizeof(desc));
            desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width=arenaBytes;
            desc.Height=1;
            desc.DepthOrArraySize=1;
            desc.MipLevels=1;
            desc.SampleDesc.Count=1;
            desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            HRESULT hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
                D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&arena.resource));
            if(FAILED(hr)){ setError("Creating a per-frame DX12 upload arena",hr); return false; }
            void *mapped=0;
            D3D12_RANGE readRange={0,0};
            hr=arena.resource->Map(0,&readRange,&mapped);
            if(FAILED(hr) || !mapped){
                setError("Mapping a per-frame DX12 upload arena",FAILED(hr)?hr:E_FAIL);
                return false;
            }
            arena.mapped=(unsigned char*)mapped;
            arena.capacity=arenaBytes;
            arena.cursor=0;
        }
        return true;
    }

    bool allocateFrameUpload(UINT64 bytes,UINT64 alignment,void **cpuAddress,
                             D3D12_GPU_VIRTUAL_ADDRESS *gpuAddress){
        if(cpuAddress) *cpuAddress=0;
        if(gpuAddress) *gpuAddress=0;
        if(!cpuAddress || !gpuAddress || !frameOpen || frameIndex>=GX_DX12_FRAME_COUNT ||
           !alignment || (alignment&(alignment-1))!=0 || bytes==0){
            lastError="The DX12 frame upload allocation request is invalid.";
            return false;
        }
        gxDX12FrameUploadArena &arena=frameUploadArenas[frameIndex];
        if(!arena.resource || !arena.mapped || !arena.capacity){
            lastError="The active DX12 frame upload arena is unavailable.";
            return false;
        }
        if(arena.cursor>UINT64_MAX-(alignment-1)){
            lastError="The DX12 frame upload arena alignment overflowed.";
            return false;
        }
        const UINT64 offset=(arena.cursor+(alignment-1))&~(alignment-1);
        if(offset>arena.capacity || bytes>arena.capacity-offset){
            lastError="The DX12 per-frame upload arena is full; increase the frame upload capacity.";
            return false;
        }
        *cpuAddress=arena.mapped+(size_t)offset;
        *gpuAddress=arena.resource->GetGPUVirtualAddress()+offset;
        arena.cursor=offset+bytes;
        if(profilerAvailable){
            gxDX12ProfilerFrameStats &stats=profilerFrameStats[frameIndex];
            ++stats.uploadAllocations;
            stats.uploadBytes+=bytes;
        }
        return true;
    }

    bool uploadDrawConstants(const gxDX12DrawConstants &constants,
                             D3D12_GPU_VIRTUAL_ADDRESS *gpuAddress){
        if(gpuAddress) *gpuAddress=0;
        if(!gpuAddress) return false;
        const UINT64 byteWidth=((UINT64)sizeof(constants)+255ULL)&~255ULL;
        void *mapped=0;
        if(!allocateFrameUpload(byteWidth,256,&mapped,gpuAddress)) return false;
        if(profilerAvailable) profilerFrameStats[frameIndex].constantBufferBytes+=byteWidth;
        memcpy(mapped,&constants,sizeof(constants));
        if(byteWidth>sizeof(constants))
            memset((unsigned char*)mapped+sizeof(constants),0,(size_t)(byteWidth-sizeof(constants)));
        return true;
    }

    bool createMeshPipeline(){
        if(!device) return false;

        D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc;
        memset(&srvHeapDesc,0,sizeof(srvHeapDesc));
        srvHeapDesc.NumDescriptors=GX_DX12_SRV_DESCRIPTOR_COUNT;
        srvHeapDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        srvHeapDesc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        HRESULT result=device->CreateDescriptorHeap(&srvHeapDesc,IID_PPV_ARGS(&srvHeap));
        if(FAILED(result)){
            setError("Creating the DX12 shader-visible texture descriptor heap",result);
            return false;
        }
        srvDescriptorSize=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        D3D12_SHADER_RESOURCE_VIEW_DESC nullSrvDesc;
        memset(&nullSrvDesc,0,sizeof(nullSrvDesc));
        nullSrvDesc.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nullSrvDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        nullSrvDesc.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        nullSrvDesc.Texture2D.MipLevels=1;
        device->CreateShaderResourceView(0,&nullSrvDesc,srvHeap->GetCPUDescriptorHandleForHeapStart());
        D3D12_SHADER_RESOURCE_VIEW_DESC nullCubeSrvDesc;
        memset(&nullCubeSrvDesc,0,sizeof(nullCubeSrvDesc));
        nullCubeSrvDesc.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nullCubeSrvDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        nullCubeSrvDesc.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBE;
        nullCubeSrvDesc.TextureCube.MipLevels=1;
        D3D12_CPU_DESCRIPTOR_HANDLE nullCubeHandle=srvHeap->GetCPUDescriptorHandleForHeapStart();
        nullCubeHandle.ptr+=srvDescriptorSize;
        device->CreateShaderResourceView(0,&nullCubeSrvDesc,nullCubeHandle);

        D3D12_DESCRIPTOR_RANGE srvRanges[17];
        memset(srvRanges,0,sizeof(srvRanges));
        D3D12_ROOT_PARAMETER rootParameters[18];
        memset(rootParameters,0,sizeof(rootParameters));
        rootParameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        rootParameters[0].Descriptor.ShaderRegister=0;
        rootParameters[0].Descriptor.RegisterSpace=0;
        rootParameters[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
        for(UINT stage=0;stage<8;++stage){
            const UINT texture2DRange=stage;
            const UINT cubeRange=8+stage;
            srvRanges[texture2DRange].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            srvRanges[texture2DRange].NumDescriptors=1;
            srvRanges[texture2DRange].BaseShaderRegister=stage;
            srvRanges[texture2DRange].RegisterSpace=0;
            srvRanges[texture2DRange].OffsetInDescriptorsFromTableStart=D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
            srvRanges[cubeRange].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            srvRanges[cubeRange].NumDescriptors=1;
            srvRanges[cubeRange].BaseShaderRegister=8+stage;
            srvRanges[cubeRange].RegisterSpace=0;
            srvRanges[cubeRange].OffsetInDescriptorsFromTableStart=D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
            rootParameters[1+stage*2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            rootParameters[1+stage*2].DescriptorTable.NumDescriptorRanges=1;
            rootParameters[1+stage*2].DescriptorTable.pDescriptorRanges=&srvRanges[texture2DRange];
            rootParameters[1+stage*2].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            rootParameters[2+stage*2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            rootParameters[2+stage*2].DescriptorTable.NumDescriptorRanges=1;
            rootParameters[2+stage*2].DescriptorTable.pDescriptorRanges=&srvRanges[cubeRange];
            rootParameters[2+stage*2].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        srvRanges[16].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRanges[16].NumDescriptors=1;
        srvRanges[16].BaseShaderRegister=16;
        srvRanges[16].RegisterSpace=0;
        srvRanges[16].OffsetInDescriptorsFromTableStart=D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
        rootParameters[17].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        rootParameters[17].DescriptorTable.NumDescriptorRanges=1;
        rootParameters[17].DescriptorTable.pDescriptorRanges=&srvRanges[16];
        rootParameters[17].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC staticSamplers[17];
        memset(staticSamplers,0,sizeof(staticSamplers));
        for(UINT sampler=0;sampler<16;++sampler){
            const UINT filterGroup=sampler/4;
            const UINT address=sampler%4;
            staticSamplers[sampler].Filter=filterGroup==0 ? D3D12_FILTER_MIN_MAG_MIP_POINT :
                (filterGroup==1 ? D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT :
                 (filterGroup==3 ? D3D12_FILTER_ANISOTROPIC : D3D12_FILTER_MIN_MAG_MIP_LINEAR));
            staticSamplers[sampler].AddressU=(address&1) ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            staticSamplers[sampler].AddressV=(address&2) ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            staticSamplers[sampler].AddressW=D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            staticSamplers[sampler].MipLODBias=0.0f;
            staticSamplers[sampler].MaxAnisotropy=filterGroup==3 ? 16 : 1;
            staticSamplers[sampler].ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
            staticSamplers[sampler].BorderColor=D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
            staticSamplers[sampler].MinLOD=0.0f;
            staticSamplers[sampler].MaxLOD=D3D12_FLOAT32_MAX;
            staticSamplers[sampler].ShaderRegister=sampler;
            staticSamplers[sampler].RegisterSpace=0;
            staticSamplers[sampler].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }

        D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc;
        memset(&rootSignatureDesc, 0, sizeof(rootSignatureDesc));
        rootSignatureDesc.NumParameters = 18;
        rootSignatureDesc.pParameters = rootParameters;
        rootSignatureDesc.NumStaticSamplers=16;
        rootSignatureDesc.pStaticSamplers=staticSamplers;
        rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> signatureBlob;
        ComPtr<ID3DBlob> signatureErrors;
        result = D3D12SerializeRootSignature(
            &rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1,
            &signatureBlob, &signatureErrors);
        if(FAILED(result)){
            if(signatureErrors && signatureErrors->GetBufferPointer()){
                lastError = "Serializing the DirectX 12 mesh root signature failed: ";
                lastError.append((const char*)signatureErrors->GetBufferPointer(), signatureErrors->GetBufferSize());
            }else{
                setError("D3D12SerializeRootSignature (mesh)", result);
            }
            return false;
        }

        result = device->CreateRootSignature(
            0, signatureBlob->GetBufferPointer(), signatureBlob->GetBufferSize(),
            IID_PPV_ARGS(&meshRootSignature));
        if(FAILED(result)){
            setError("Creating the DirectX 12 mesh root signature", result);
            return false;
        }

        ComPtr<ID3DBlob> vertexShader;
        ComPtr<ID3DBlob> pixelShader;
        ComPtr<ID3DBlob> shaderErrors;
        result = D3DCompile(
            gxDX12MeshShader, sizeof(gxDX12MeshShader)-1,
            "BlitzDX_Stage6_IndexedMesh.hlsl", 0, 0, "VSMain", "vs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS, 0, &vertexShader, &shaderErrors);
        if(FAILED(result)){
            if(shaderErrors && shaderErrors->GetBufferPointer()){
                lastError = "Compiling the DirectX 12 mesh vertex shader failed: ";
                lastError.append((const char*)shaderErrors->GetBufferPointer(), shaderErrors->GetBufferSize());
            }else{
                setError("D3DCompile (mesh vertex shader)", result);
            }
            return false;
        }

        shaderErrors.Reset();
        result = D3DCompile(
            gxDX12MeshShader, sizeof(gxDX12MeshShader)-1,
            "BlitzDX_Stage6_IndexedMesh.hlsl", 0, 0, "PSMain", "ps_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS, 0, &pixelShader, &shaderErrors);
        if(FAILED(result)){
            if(shaderErrors && shaderErrors->GetBufferPointer()){
                lastError = "Compiling the DirectX 12 mesh pixel shader failed: ";
                lastError.append((const char*)shaderErrors->GetBufferPointer(), shaderErrors->GetBufferSize());
            }else{
                setError("D3DCompile (mesh pixel shader)", result);
            }
            return false;
        }

        D3D12_INPUT_ELEMENT_DESC inputElements[5];
        memset(inputElements, 0, sizeof(inputElements));
        inputElements[0].SemanticName = "POSITION";
        inputElements[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
        inputElements[0].InputSlot = 0;
        inputElements[0].AlignedByteOffset = 0;
        inputElements[0].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        inputElements[1].SemanticName = "COLOR";
        inputElements[1].Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        inputElements[1].InputSlot = 0;
        inputElements[1].AlignedByteOffset = 12;
        inputElements[1].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        inputElements[2].SemanticName = "NORMAL";
        inputElements[2].Format = DXGI_FORMAT_R32G32B32_FLOAT;
        inputElements[2].InputSlot = 0;
        inputElements[2].AlignedByteOffset = 28;
        inputElements[2].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        inputElements[3].SemanticName = "TEXCOORD";
        inputElements[3].SemanticIndex = 0;
        inputElements[3].Format = DXGI_FORMAT_R32G32_FLOAT;
        inputElements[3].InputSlot = 0;
        inputElements[3].AlignedByteOffset = 40;
        inputElements[3].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        inputElements[4].SemanticName = "TEXCOORD";
        inputElements[4].SemanticIndex = 1;
        inputElements[4].Format = DXGI_FORMAT_R32G32_FLOAT;
        inputElements[4].InputSlot = 0;
        inputElements[4].AlignedByteOffset = 48;
        inputElements[4].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pipelineDesc;
        memset(&pipelineDesc, 0, sizeof(pipelineDesc));
        pipelineDesc.pRootSignature = meshRootSignature.Get();
        pipelineDesc.VS.pShaderBytecode = vertexShader->GetBufferPointer();
        pipelineDesc.VS.BytecodeLength = vertexShader->GetBufferSize();
        pipelineDesc.PS.pShaderBytecode = pixelShader->GetBufferPointer();
        pipelineDesc.PS.BytecodeLength = pixelShader->GetBufferSize();
        pipelineDesc.BlendState.AlphaToCoverageEnable = FALSE;
        pipelineDesc.BlendState.IndependentBlendEnable = FALSE;
        pipelineDesc.BlendState.RenderTarget[0].BlendEnable = FALSE;
        pipelineDesc.BlendState.RenderTarget[0].LogicOpEnable = FALSE;
        pipelineDesc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
        pipelineDesc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
        pipelineDesc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
        pipelineDesc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
        pipelineDesc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
        pipelineDesc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        pipelineDesc.BlendState.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOOP;
        pipelineDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pipelineDesc.SampleMask = UINT_MAX;
        pipelineDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pipelineDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pipelineDesc.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
        pipelineDesc.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
        pipelineDesc.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
        pipelineDesc.RasterizerState.DepthClipEnable = TRUE;
        pipelineDesc.RasterizerState.MultisampleEnable = FALSE;
        pipelineDesc.RasterizerState.AntialiasedLineEnable = FALSE;
        pipelineDesc.RasterizerState.ForcedSampleCount = 0;
        pipelineDesc.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
        pipelineDesc.DepthStencilState.DepthEnable = TRUE;
        pipelineDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pipelineDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pipelineDesc.DepthStencilState.StencilEnable = FALSE;
        pipelineDesc.DepthStencilState.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
        pipelineDesc.DepthStencilState.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
        pipelineDesc.InputLayout.pInputElementDescs = inputElements;
        pipelineDesc.InputLayout.NumElements = 5;
        pipelineDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pipelineDesc.NumRenderTargets = 1;
        pipelineDesc.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
        pipelineDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pipelineDesc.SampleDesc.Count = 1;
        // The standalone diagnostic cube is drawn into the main HDR scene target.
        pipelineDesc.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;
        result = device->CreateGraphicsPipelineState(&pipelineDesc, IID_PPV_ARGS(&meshPipelineState));
        if(FAILED(result)){
            setError("ID3D12Device::CreateGraphicsPipelineState (indexed mesh)", result);
            return false;
        }
        // Legacy camera-to-texture targets remain BGRA8, while the swapchain
        // scene uses its own HDR PSO family.
        pipelineDesc.RTVFormats[0]=DXGI_FORMAT_B8G8R8A8_UNORM;

        // Build native blend/depth variants once. The scene already separates
        // opaque and transparent queues and selects ZMODE_CMPONLY for its
        // transparent pass, so no per-frame PSO creation or sorting is needed.
        for(int blendMode=0;blendMode<4;++blendMode){
            for(int depthMode=0;depthMode<3;++depthMode){
             for(int twoSided=0;twoSided<2;++twoSided){
              for(int wireframe=0;wireframe<2;++wireframe){
               for(int flipped=0;flipped<2;++flipped){
                D3D12_GRAPHICS_PIPELINE_STATE_DESC variant=pipelineDesc;
                variant.RasterizerState.CullMode=twoSided ? D3D12_CULL_MODE_NONE : D3D12_CULL_MODE_BACK;
                variant.RasterizerState.FrontCounterClockwise=flipped ? TRUE : FALSE;
                variant.RasterizerState.FillMode=wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
                D3D12_RENDER_TARGET_BLEND_DESC &target=variant.BlendState.RenderTarget[0];
                target.BlendEnable=(blendMode!=0) ? TRUE : FALSE;
                if(blendMode==1){ // standard source-alpha blending
                    target.SrcBlend=D3D12_BLEND_SRC_ALPHA;
                    target.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
                    target.SrcBlendAlpha=D3D12_BLEND_ONE;
                    target.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;
                }else if(blendMode==2){ // destination-color multiplication
                    target.SrcBlend=D3D12_BLEND_DEST_COLOR;
                    target.DestBlend=D3D12_BLEND_ZERO;
                    target.SrcBlendAlpha=D3D12_BLEND_ZERO;
                    target.DestBlendAlpha=D3D12_BLEND_ONE;
                }else if(blendMode==3){ // additive, scaled by source alpha
                    target.SrcBlend=D3D12_BLEND_SRC_ALPHA;
                    target.DestBlend=D3D12_BLEND_ONE;
                    target.SrcBlendAlpha=D3D12_BLEND_ONE;
                    target.DestBlendAlpha=D3D12_BLEND_ONE;
                }else{
                    target.SrcBlend=D3D12_BLEND_ONE;
                    target.DestBlend=D3D12_BLEND_ZERO;
                    target.SrcBlendAlpha=D3D12_BLEND_ONE;
                    target.DestBlendAlpha=D3D12_BLEND_ZERO;
                }
                target.BlendOp=D3D12_BLEND_OP_ADD;
                target.BlendOpAlpha=D3D12_BLEND_OP_ADD;
                if(depthMode==0){ // ZMODE_NORMAL
                    variant.DepthStencilState.DepthEnable=TRUE;
                    variant.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
                    variant.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS;
                }else if(depthMode==1){ // ZMODE_DISABLE
                    variant.DepthStencilState.DepthEnable=FALSE;
                    variant.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
                    variant.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
                }else{ // ZMODE_CMPONLY: test against opaque depth, never write
                    variant.DepthStencilState.DepthEnable=TRUE;
                    variant.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
                    variant.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS;
                }
                result=device->CreateGraphicsPipelineState(&variant,IID_PPV_ARGS(&enginePipelineStates[blendMode][depthMode][twoSided][wireframe][flipped]));
                if(FAILED(result)){
                    setError("ID3D12Device::CreateGraphicsPipelineState (engine blend/depth/raster variant)",result);
                    return false;
                }
                // Main HDR scene and isolated 2D overlay both use one color target
                // when SSR is disabled or when drawing the post-processed HUD.
                variant.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;
                variant.NumRenderTargets=1;
                result=device->CreateGraphicsPipelineState(&variant,IID_PPV_ARGS(&engineHDRSinglePipelineStates[blendMode][depthMode][twoSided][wireframe][flipped]));
                if(FAILED(result)){
                    setError("ID3D12Device::CreateGraphicsPipelineState (single-target HDR engine variant)",result);
                    return false;
                }
                variant.NumRenderTargets=2;
                variant.RTVFormats[1]=DXGI_FORMAT_R8G8_UNORM;
                variant.BlendState.IndependentBlendEnable=TRUE;
                D3D12_RENDER_TARGET_BLEND_DESC &materialTarget=variant.BlendState.RenderTarget[1];
                memset(&materialTarget,0,sizeof(materialTarget));
                materialTarget.BlendEnable=FALSE;
                materialTarget.LogicOpEnable=FALSE;
                materialTarget.SrcBlend=D3D12_BLEND_ONE;
                materialTarget.DestBlend=D3D12_BLEND_ZERO;
                materialTarget.BlendOp=D3D12_BLEND_OP_ADD;
                materialTarget.SrcBlendAlpha=D3D12_BLEND_ONE;
                materialTarget.DestBlendAlpha=D3D12_BLEND_ZERO;
                materialTarget.BlendOpAlpha=D3D12_BLEND_OP_ADD;
                materialTarget.LogicOp=D3D12_LOGIC_OP_NOOP;
                // Transparent draws must not replace the underlying opaque surface's SSR material data.
                materialTarget.RenderTargetWriteMask=(blendMode==0) ?
                    D3D12_COLOR_WRITE_ENABLE_ALL : 0;
                result=device->CreateGraphicsPipelineState(&variant,IID_PPV_ARGS(&engineHDRPipelineStates[blendMode][depthMode][twoSided][wireframe][flipped]));
                if(FAILED(result)){
                    setError("ID3D12Device::CreateGraphicsPipelineState (engine HDR blend/depth/raster variant)",result);
                    return false;
                }
               }
              }
             }
            }
        }
        return true;
    }

    bool createMeshBuffers(){
        if(!device || !commandQueue || !commandList || !commandAllocators[frameIndex]) return false;

        gxDX12MeshVertex vertices[24] = {
            // Front face
            {{-1.0f,-1.0f,-1.0f},{1.00f,0.25f,0.18f,1.0f}},
            {{-1.0f, 1.0f,-1.0f},{1.00f,0.25f,0.18f,1.0f}},
            {{ 1.0f, 1.0f,-1.0f},{1.00f,0.25f,0.18f,1.0f}},
            {{ 1.0f,-1.0f,-1.0f},{1.00f,0.25f,0.18f,1.0f}},
            // Back face
            {{ 1.0f,-1.0f, 1.0f},{0.20f,0.75f,1.00f,1.0f}},
            {{ 1.0f, 1.0f, 1.0f},{0.20f,0.75f,1.00f,1.0f}},
            {{-1.0f, 1.0f, 1.0f},{0.20f,0.75f,1.00f,1.0f}},
            {{-1.0f,-1.0f, 1.0f},{0.20f,0.75f,1.00f,1.0f}},
            // Left face
            {{-1.0f,-1.0f, 1.0f},{0.35f,1.00f,0.42f,1.0f}},
            {{-1.0f, 1.0f, 1.0f},{0.35f,1.00f,0.42f,1.0f}},
            {{-1.0f, 1.0f,-1.0f},{0.35f,1.00f,0.42f,1.0f}},
            {{-1.0f,-1.0f,-1.0f},{0.35f,1.00f,0.42f,1.0f}},
            // Right face
            {{ 1.0f,-1.0f,-1.0f},{1.00f,0.75f,0.20f,1.0f}},
            {{ 1.0f, 1.0f,-1.0f},{1.00f,0.75f,0.20f,1.0f}},
            {{ 1.0f, 1.0f, 1.0f},{1.00f,0.75f,0.20f,1.0f}},
            {{ 1.0f,-1.0f, 1.0f},{1.00f,0.75f,0.20f,1.0f}},
            // Top face
            {{-1.0f, 1.0f,-1.0f},{0.75f,0.35f,1.00f,1.0f}},
            {{-1.0f, 1.0f, 1.0f},{0.75f,0.35f,1.00f,1.0f}},
            {{ 1.0f, 1.0f, 1.0f},{0.75f,0.35f,1.00f,1.0f}},
            {{ 1.0f, 1.0f,-1.0f},{0.75f,0.35f,1.00f,1.0f}},
            // Bottom face
            {{-1.0f,-1.0f, 1.0f},{0.20f,0.90f,0.90f,1.0f}},
            {{-1.0f,-1.0f,-1.0f},{0.20f,0.90f,0.90f,1.0f}},
            {{ 1.0f,-1.0f,-1.0f},{0.20f,0.90f,0.90f,1.0f}},
            {{ 1.0f,-1.0f, 1.0f},{0.20f,0.90f,0.90f,1.0f}}
        };
        const FLOAT faceNormals[6][3] = {
            {0.0f,0.0f,-1.0f}, {0.0f,0.0f,1.0f},
            {-1.0f,0.0f,0.0f}, {1.0f,0.0f,0.0f},
            {0.0f,1.0f,0.0f}, {0.0f,-1.0f,0.0f}
        };
        const FLOAT faceTexcoords[4][2]={{0.0f,1.0f},{0.0f,0.0f},{1.0f,0.0f},{1.0f,1.0f}};
        for(int face=0;face<6;++face){
            for(int vertex=0;vertex<4;++vertex){
                memcpy(vertices[face*4+vertex].normal,faceNormals[face],sizeof(faceNormals[face]));
                memcpy(vertices[face*4+vertex].texcoord0,faceTexcoords[vertex],sizeof(faceTexcoords[vertex]));
            }
        }

        const UINT16 indices[36] = {
             0, 1, 2,  0, 2, 3,
             4, 5, 6,  4, 6, 7,
             8, 9,10,  8,10,11,
            12,13,14, 12,14,15,
            16,17,18, 16,18,19,
            20,21,22, 20,22,23
        };

        D3D12_HEAP_PROPERTIES defaultHeap;
        memset(&defaultHeap, 0, sizeof(defaultHeap));
        defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
        defaultHeap.CreationNodeMask = 1;
        defaultHeap.VisibleNodeMask = 1;

        D3D12_HEAP_PROPERTIES uploadHeap;
        memset(&uploadHeap, 0, sizeof(uploadHeap));
        uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
        uploadHeap.CreationNodeMask = 1;
        uploadHeap.VisibleNodeMask = 1;

        D3D12_RESOURCE_DESC vertexDesc;
        memset(&vertexDesc, 0, sizeof(vertexDesc));
        vertexDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        vertexDesc.Width = sizeof(vertices);
        vertexDesc.Height = 1;
        vertexDesc.DepthOrArraySize = 1;
        vertexDesc.MipLevels = 1;
        vertexDesc.SampleDesc.Count = 1;
        vertexDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        D3D12_RESOURCE_DESC indexDesc = vertexDesc;
        indexDesc.Width = sizeof(indices);

        HRESULT result = device->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &vertexDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, 0, IID_PPV_ARGS(&meshVertexBuffer));
        if(FAILED(result)){
            setError("Creating the DirectX 12 default-heap vertex buffer", result);
            return false;
        }

        result = device->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &indexDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, 0, IID_PPV_ARGS(&meshIndexBuffer));
        if(FAILED(result)){
            setError("Creating the DirectX 12 default-heap index buffer", result);
            return false;
        }

        ComPtr<ID3D12Resource> vertexUpload;
        ComPtr<ID3D12Resource> indexUpload;
        result = device->CreateCommittedResource(
            &uploadHeap, D3D12_HEAP_FLAG_NONE, &vertexDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, 0, IID_PPV_ARGS(&vertexUpload));
        if(FAILED(result)){
            setError("Creating the DirectX 12 vertex upload buffer", result);
            return false;
        }
        result = device->CreateCommittedResource(
            &uploadHeap, D3D12_HEAP_FLAG_NONE, &indexDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, 0, IID_PPV_ARGS(&indexUpload));
        if(FAILED(result)){
            setError("Creating the DirectX 12 index upload buffer", result);
            return false;
        }

        D3D12_RANGE readRange;
        readRange.Begin = 0;
        readRange.End = 0;
        void *mappedData = 0;
        result = vertexUpload->Map(0, &readRange, &mappedData);
        if(FAILED(result) || !mappedData){
            setError("Mapping the DirectX 12 vertex upload buffer", FAILED(result) ? result : E_FAIL);
            return false;
        }
        memcpy(mappedData, vertices, sizeof(vertices));
        D3D12_RANGE vertexWrittenRange;
        vertexWrittenRange.Begin = 0;
        vertexWrittenRange.End = sizeof(vertices);
        vertexUpload->Unmap(0, &vertexWrittenRange);

        mappedData = 0;
        result = indexUpload->Map(0, &readRange, &mappedData);
        if(FAILED(result) || !mappedData){
            setError("Mapping the DirectX 12 index upload buffer", FAILED(result) ? result : E_FAIL);
            return false;
        }
        memcpy(mappedData, indices, sizeof(indices));
        D3D12_RANGE indexWrittenRange;
        indexWrittenRange.Begin = 0;
        indexWrittenRange.End = sizeof(indices);
        indexUpload->Unmap(0, &indexWrittenRange);

        result = commandAllocators[frameIndex]->Reset();
        if(FAILED(result)){
            setError("Resetting the DirectX 12 allocator for mesh upload", result);
            return false;
        }
        result = commandList->Reset(commandAllocators[frameIndex].Get(), 0);
        if(FAILED(result)){
            setError("Resetting the DirectX 12 command list for mesh upload", result);
            return false;
        }

        commandList->CopyBufferRegion(meshVertexBuffer.Get(), 0, vertexUpload.Get(), 0, sizeof(vertices));
        commandList->CopyBufferRegion(meshIndexBuffer.Get(), 0, indexUpload.Get(), 0, sizeof(indices));

        D3D12_RESOURCE_BARRIER barriers[2];
        memset(barriers, 0, sizeof(barriers));
        barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[0].Transition.pResource = meshVertexBuffer.Get();
        barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        barriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[1].Transition.pResource = meshIndexBuffer.Get();
        barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_INDEX_BUFFER;
        barriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        recordResourceBarrier(2, barriers);

        result = commandList->Close();
        if(FAILED(result)){
            setError("Closing the DirectX 12 mesh upload command list", result);
            return false;
        }
        ID3D12CommandList *lists[1] = {commandList.Get()};
        commandQueue->ExecuteCommandLists(1, lists);
        if(!waitForGPU()) return false;

        meshVertexBufferView.BufferLocation = meshVertexBuffer->GetGPUVirtualAddress();
        meshVertexBufferView.SizeInBytes = sizeof(vertices);
        meshVertexBufferView.StrideInBytes = sizeof(gxDX12MeshVertex);
        meshIndexBufferView.BufferLocation = meshIndexBuffer->GetGPUVirtualAddress();
        meshIndexBufferView.SizeInBytes = sizeof(indices);
        meshIndexBufferView.Format = DXGI_FORMAT_R16_UINT;
        return true;
    }

    void drawIndexedCube(){
        if(!commandList || !meshPipelineState || !meshRootSignature ||
           !meshVertexBuffer || !meshIndexBuffer || !depthBuffer) return;

        FLOAT rotationX[4][4];
        FLOAT rotationY[4][4];
        FLOAT world[4][4];
        FLOAT view[4][4];
        FLOAT projection[4][4];
        FLOAT worldView[4][4];
        FLOAT worldViewProjection[4][4];

        const FLOAT elapsedSeconds = (FLOAT)(GetTickCount() - animationStartMilliseconds) * 0.001f;
        const FLOAT angleX = elapsedSeconds * 0.37f;
        const FLOAT angleY = elapsedSeconds * 0.61f;
        const FLOAT cosX = cosf(angleX);
        const FLOAT sinX = sinf(angleX);
        const FLOAT cosY = cosf(angleY);
        const FLOAT sinY = sinf(angleY);

        gxDX12MatrixIdentity(rotationX);
        rotationX[1][1] = cosX;
        rotationX[1][2] = sinX;
        rotationX[2][1] = -sinX;
        rotationX[2][2] = cosX;

        gxDX12MatrixIdentity(rotationY);
        rotationY[0][0] = cosY;
        rotationY[0][2] = -sinY;
        rotationY[2][0] = sinY;
        rotationY[2][2] = cosY;

        gxDX12MatrixMultiply(rotationX, rotationY, world);
        gxDX12MatrixIdentity(view);
        view[3][2] = 5.0f;

        gxDX12MatrixIdentity(projection);
        const FLOAT fieldOfView = 0.78539816339f;
        const FLOAT nearPlane = 0.1f;
        const FLOAT farPlane = 100.0f;
        const FLOAT aspectRatio = (FLOAT)width / (FLOAT)height;
        const FLOAT yScale = 1.0f / tanf(fieldOfView * 0.5f);
        projection[0][0] = yScale / aspectRatio;
        projection[1][1] = yScale;
        projection[2][2] = farPlane / (farPlane - nearPlane);
        projection[2][3] = 1.0f;
        projection[3][2] = -(nearPlane * farPlane) / (farPlane - nearPlane);
        projection[3][3] = 0.0f;

        gxDX12MatrixMultiply(world, view, worldView);
        gxDX12MatrixMultiply(worldView, projection, worldViewProjection);

        gxDX12DrawConstants constants;
        memset(&constants,0,sizeof(constants));
        memcpy(constants.worldViewProjection,&worldViewProjection[0][0],sizeof(constants.worldViewProjection));
        memcpy(constants.worldView,&worldView[0][0],sizeof(constants.worldView));
        gxDX12BuildNormalMatrix(worldView,constants.normalMatrix);
        constants.materialColor[0]=constants.materialColor[1]=constants.materialColor[2]=constants.materialColor[3]=1.0f;
        constants.ambient[0]=constants.ambient[1]=constants.ambient[2]=0.22f;
        constants.ambient[3]=1.0f;
        constants.renderFeatures[0]=2.0f;
        constants.lights[0].positionType[3]=0.0f;
        constants.lights[0].directionRange[0]=-0.35f;
        constants.lights[0].directionRange[1]=-0.65f;
        constants.lights[0].directionRange[2]=0.68f;
        constants.lights[0].diffuseColor[0]=constants.lights[0].diffuseColor[1]=constants.lights[0].diffuseColor[2]=1.0f;

        gxRendererDX12MeshBuffers *drawBuffers=new gxRendererDX12MeshBuffers();
        if(!createDrawConstantsBuffer(constants,drawBuffers->constantsBuffer)){ delete drawBuffers; return; }
        frameMeshBuffers[frameIndex].push_back(drawBuffers);
        ID3D12DescriptorHeap *descriptorHeaps[1]={srvHeap.Get()};
        commandList->SetDescriptorHeaps(1,descriptorHeaps);
        commandList->SetGraphicsRootSignature(meshRootSignature.Get());
        bindPipeline(meshPipelineState.Get());
        commandList->SetGraphicsRootConstantBufferView(0,drawBuffers->constantsBuffer->GetGPUVirtualAddress());
        for(int stage=0;stage<8;++stage){
            D3D12_GPU_DESCRIPTOR_HANDLE null2D=srvHeap->GetGPUDescriptorHandleForHeapStart();
            D3D12_GPU_DESCRIPTOR_HANDLE nullCube=null2D;
            nullCube.ptr+=(UINT64)srvDescriptorSize;
            commandList->SetGraphicsRootDescriptorTable(1+stage*2,null2D);
            commandList->SetGraphicsRootDescriptorTable(2+stage*2,nullCube);
        }
        D3D12_GPU_DESCRIPTOR_HANDLE shadowHandle=srvHeap->GetGPUDescriptorHandleForHeapStart();
        shadowHandle.ptr+=(UINT64)GX_DX12_SHADOW_DESCRIPTOR_INDEX*(UINT64)srvDescriptorSize;
        commandList->SetGraphicsRootDescriptorTable(17,shadowHandle);
        commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commandList->IASetVertexBuffers(0, 1, &meshVertexBufferView);
        commandList->IASetIndexBuffer(&meshIndexBufferView);
        commandList->DrawIndexedInstanced(36, 1, 0, 0, 0);
    }

    void releaseResources(){
        if(commandQueue && fence && fenceEvent && !deviceLost) waitForGPU();

        if(fenceEvent){
            CloseHandle(fenceEvent);
            fenceEvent = 0;
        }

        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i){
            releaseFrameMeshBuffers(i);
            releaseRetiredMeshBuffers(i);
            for(std::map<unsigned long long,gxRendererDX12MeshBuffers*>::iterator mesh=frameMeshCache[i].begin();
                mesh!=frameMeshCache[i].end();++mesh) delete mesh->second;
            frameMeshCache[i].clear();
            frameTextureUploads[i].clear();
            frameDynamicResources[i].clear();
            frameTransientTextures[i].clear();
            gxDX12FrameUploadArena &arena=frameUploadArenas[i];
            if(arena.resource && arena.mapped){
                D3D12_RANGE writtenRange={0,(SIZE_T)arena.capacity};
                arena.resource->Unmap(0,&writtenRange);
            }
            arena.mapped=0;
            arena.capacity=0;
            arena.cursor=0;
            arena.resource.Reset();
        }
        if(profilerReadbackBuffer && profilerReadbackMapped){
            D3D12_RANGE writtenRange={0,0};
            profilerReadbackBuffer->Unmap(0,&writtenRange);
        }
        profilerReadbackMapped=0;
        profilerReadbackBuffer.Reset();
        profilerQueryHeap.Reset();
        profilerAvailable=false;
        profilerTimestampFrequency=0;
        memset(profilerFramePending,0,sizeof(profilerFramePending));
        memset(profilerFrameStats,0,sizeof(profilerFrameStats));
        memset(&profilerWindowStats,0,sizeof(profilerWindowStats));
        profilerWindowFrames=0;
        memset(profilerSums,0,sizeof(profilerSums));
        profilerReport.clear();
        pendingMeshReleaseIds.clear();
        textureCache.clear();
        canvasRenderTargets.clear();
        releasePostFXTargets();
        activeRenderTargetId=0;
        activeRenderTargetCanvas=0;
        activeRenderWidth=width;
        activeRenderHeight=height;
        srvHeap.Reset();
        srvDescriptorSize=0;
        nextTextureDescriptor=2;
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i)
            transientTextureDescriptorCursor[i]=GX_DX12_TRANSIENT_DESCRIPTOR_BASE+
                i*GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME;
        activeTextureStageCount=0;
        activeRenderFeatures=0;
        for(int stage=0;stage<8;++stage) activeTextureStages[stage]=gxDX12TextureStage();
        releaseBackBuffers();
        for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i){
            commandAllocators[i].Reset();
            frameFenceValues[i]=0;
        }
        commandList.Reset();
        meshIndexBuffer.Reset();
        meshVertexBuffer.Reset();
        meshPipelineState.Reset();
        shadowPipelineState.Reset();
        shadowMap.Reset();
        postFXBloomPipelineState.Reset();
        postFXGodRaysPipelineState.Reset();
        postFXCompositePipelineState.Reset();
        postFXRootSignature.Reset();
        for(int blendMode=0;blendMode<4;++blendMode)
            for(int depthMode=0;depthMode<3;++depthMode)
                for(int twoSided=0;twoSided<2;++twoSided)
                    for(int wireframe=0;wireframe<2;++wireframe)
                        for(int flipped=0;flipped<2;++flipped){
                            enginePipelineStates[blendMode][depthMode][twoSided][wireframe][flipped].Reset();
                            engineHDRSinglePipelineStates[blendMode][depthMode][twoSided][wireframe][flipped].Reset();
                            engineHDRPipelineStates[blendMode][depthMode][twoSided][wireframe][flipped].Reset();
                        }
        meshRootSignature.Reset();
        memset(&meshVertexBufferView, 0, sizeof(meshVertexBufferView));
        memset(&meshIndexBufferView, 0, sizeof(meshIndexBufferView));
        depthBuffer.Reset();
        shadowMapState=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        queuedSceneDraws.clear();
        dsvHeap.Reset();
        dsvDescriptorSize = 0;
        animationStartMilliseconds = 0;
        rtvHeap.Reset();
        fence.Reset();
        swapChain.Reset();
        commandQueue.Reset();
        device.Reset();
        factory.Reset();

        window = 0;
        width = 0;
        height = 0;
        pendingResize = false;
        pendingWidth = pendingHeight = 0;
        frameIndex = 0;
        rtvDescriptorSize = 0;
        nextFenceValue = 0;
        initialized = false;
        suspended = false;
        hardwareAcceleration = false;
        drawTestPattern = false;
        deviceLost = false;
        frameOpen = false;
        frameSubmitted = false;
    }
};

gxRendererDX12::gxRendererDX12():impl(new gxRendererDX12Impl){
}

gxRendererDX12::~gxRendererDX12(){
    shutdown();
    delete impl;
    impl = 0;
}

gxRendererType gxRendererDX12::getType() const{
    return GX_RENDERER_DIRECTX12;
}

const char *gxRendererDX12::getName() const{
    return "DirectX 12";
}

bool gxRendererDX12::initialize(const gxRendererCreateInfo &createInfo){
    if(!impl) return false;

    shutdown();
    impl->lastError.clear();
    impl->deviceLost = false;
    impl->createInfo = createInfo;

    if(!createInfo.window || !IsWindow(createInfo.window)){
        impl->lastError = "A valid Win32 window is required for the DirectX 12 renderer.";
        return false;
    }
    if(createInfo.width <= 0 || createInfo.height <= 0){
        impl->lastError = "The DirectX 12 renderer requires a non-zero initial window size.";
        return false;
    }
    if(createInfo.windowMode == GX_RENDERER_FULLSCREEN){
        impl->lastError = "Stage 3 supports windowed and borderless windows. Exclusive fullscreen is not implemented yet.";
        return false;
    }

    impl->window = createInfo.window;
    impl->width = (UINT)createInfo.width;
    impl->drawTestPattern = createInfo.drawTestPattern;
    impl->height = (UINT)createInfo.height;

#if defined(_DEBUG)
    {
        ComPtr<ID3D12Debug> debugController;
        if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController)))){
            debugController->EnableDebugLayer();
        }
    }
#endif

    HRESULT result = CreateDXGIFactory2(0, IID_PPV_ARGS(&impl->factory));
    if(FAILED(result)){
        impl->setError("CreateDXGIFactory2", result);
        shutdown();
        return false;
    }

    // Prefer a real hardware adapter. Software adapters are considered only
    // through the explicit WARP fallback below.
    ComPtr<IDXGIAdapter1> adapter;
    for(UINT adapterIndex=0;;++adapterIndex){
        result = impl->factory->EnumAdapters1(adapterIndex, &adapter);
        if(result == DXGI_ERROR_NOT_FOUND) break;
        if(FAILED(result)){
            impl->setError("IDXGIFactory::EnumAdapters1", result);
            shutdown();
            return false;
        }

        DXGI_ADAPTER_DESC1 adapterDesc;
        memset(&adapterDesc, 0, sizeof(adapterDesc));
        adapter->GetDesc1(&adapterDesc);
        if(adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE){
            adapter.Reset();
            continue;
        }

        result = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                   IID_PPV_ARGS(&impl->device));
        if(SUCCEEDED(result)){
            impl->hardwareAcceleration = true;
            break;
        }
        adapter.Reset();
    }

    if(!impl->device){
        adapter.Reset();
        result = impl->factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter));
        if(SUCCEEDED(result)){
            result = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                       IID_PPV_ARGS(&impl->device));
        }
        if(FAILED(result)){
            impl->setError("Creating a Direct3D 12 device (hardware and WARP)", result);
            shutdown();
            return false;
        }
        impl->hardwareAcceleration = false;
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc;
    memset(&queueDesc, 0, sizeof(queueDesc));
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    result = impl->device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&impl->commandQueue));
    if(FAILED(result)){
        impl->setError("ID3D12Device::CreateCommandQueue", result);
        shutdown();
        return false;
    }
    // GPU timestamp profiling is optional and must not prevent renderer startup.
    impl->createTimestampProfiler();

    DXGI_SWAP_CHAIN_DESC1 swapChainDesc;
    memset(&swapChainDesc, 0, sizeof(swapChainDesc));
    swapChainDesc.Width = impl->width;
    swapChainDesc.Height = impl->height;
    swapChainDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDesc.BufferCount = GX_DX12_FRAME_COUNT;
    swapChainDesc.Scaling = DXGI_SCALING_STRETCH;
    swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapChainDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> swapChain1;
    result = impl->factory->CreateSwapChainForHwnd(
        impl->commandQueue.Get(), impl->window, &swapChainDesc, 0, 0, &swapChain1);
    if(FAILED(result)){
        impl->setError("IDXGIFactory::CreateSwapChainForHwnd", result);
        shutdown();
        return false;
    }

    result = swapChain1.As(&impl->swapChain);
    if(FAILED(result)){
        impl->setError("Querying IDXGISwapChain3", result);
        shutdown();
        return false;
    }
    impl->factory->MakeWindowAssociation(impl->window, DXGI_MWA_NO_ALT_ENTER);
    impl->frameIndex = impl->swapChain->GetCurrentBackBufferIndex();

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc;
    memset(&rtvHeapDesc, 0, sizeof(rtvHeapDesc));
    rtvHeapDesc.NumDescriptors = GX_DX12_FRAME_COUNT * 8;
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    result = impl->device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&impl->rtvHeap));
    if(FAILED(result)){
        impl->setError("ID3D12Device::CreateDescriptorHeap", result);
        shutdown();
        return false;
    }
    impl->rtvDescriptorSize = impl->device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    if(!impl->createBackBufferViews()){
        shutdown();
        return false;
    }
    if(!impl->createDepthBuffer()){
        shutdown();
        return false;
    }

    for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i){
        result = impl->device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&impl->commandAllocators[i]));
        if(FAILED(result)){
            impl->setError("ID3D12Device::CreateCommandAllocator", result);
            shutdown();
            return false;
        }
    }

    result = impl->device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, impl->commandAllocators[impl->frameIndex].Get(),
        0, IID_PPV_ARGS(&impl->commandList));
    if(FAILED(result)){
        impl->setError("ID3D12Device::CreateCommandList", result);
        shutdown();
        return false;
    }
    result = impl->commandList->Close();
    if(FAILED(result)){
        impl->setError("ID3D12GraphicsCommandList::Close", result);
        shutdown();
        return false;
    }

    result = impl->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&impl->fence));
    if(FAILED(result)){
        impl->setError("ID3D12Device::CreateFence", result);
        shutdown();
        return false;
    }

    impl->fenceEvent = CreateEvent(0, FALSE, FALSE, 0);
    if(!impl->fenceEvent){
        impl->setError("CreateEvent for the DirectX 12 fence", HRESULT_FROM_WIN32(GetLastError()));
        shutdown();
        return false;
    }

    if(!impl->createFrameUploadArenas()){
        shutdown();
        return false;
    }

    if(!impl->createMeshPipeline() || !impl->createShadowResources() || !impl->createPostFXPipeline() ||
       !impl->createPostFXResources() || !impl->createMeshBuffers()){
        shutdown();
        return false;
    }

    impl->animationStartMilliseconds = GetTickCount();
    impl->initialized = true;
    return true;
}

void gxRendererDX12::shutdown(){
    if(impl) impl->releaseResources();
}

bool gxRendererDX12::resize(int width, int height){
    if(!impl || !impl->initialized || impl->deviceLost) return false;
    if(width <= 0 || height <= 0){
        if(impl->frameOpen || impl->frameSubmitted){
            // WM_SIZE can arrive while the application is finishing a frame.
            // Defer releasing swapchain resources until after Present/fencing.
            impl->pendingResize = true;
            impl->pendingWidth = 0;
            impl->pendingHeight = 0;
            return true;
        }
        impl->pendingResize = false;
        impl->suspended = true;
        return true;
    }
    if(impl->frameOpen || impl->frameSubmitted){
        impl->pendingResize = true;
        impl->pendingWidth = width;
        impl->pendingHeight = height;
        impl->createInfo.width = width;
        impl->createInfo.height = height;
        return true;
    }
    impl->createInfo.width = width;
    impl->createInfo.height = height;
    impl->pendingResize = false;
    if((UINT)width == impl->width && (UINT)height == impl->height){
        impl->suspended = false;
        return true;
    }
    if(!impl->waitForGPU()) return false;
    for(UINT i=0;i<GX_DX12_FRAME_COUNT;++i) impl->releaseFrameMeshBuffers(i);

    impl->releaseBackBuffers();
    impl->releasePostFXTargets();
    impl->depthBuffer.Reset();
    HRESULT result = impl->swapChain->ResizeBuffers(
        GX_DX12_FRAME_COUNT, (UINT)width, (UINT)height,
        DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    if(FAILED(result)){
        impl->setError("IDXGISwapChain::ResizeBuffers", result);
        return false;
    }

    impl->width = (UINT)width;
    impl->height = (UINT)height;
    impl->frameIndex = impl->swapChain->GetCurrentBackBufferIndex();
    if(!impl->createBackBufferViews()) return false;
    if(!impl->createDepthBuffer()) return false;
    if(!impl->createPostFXResources()) return false;

    impl->suspended = false;
    return true;
}

bool gxRendererDX12::recover(){
    if(!impl){
        return false;
    }

    // Keep the same HWND and current client dimensions. shutdown() releases
    // the failed device but deliberately leaves createInfo intact.
    gxRendererCreateInfo savedCreateInfo = impl->createInfo;
    if(!savedCreateInfo.window || !IsWindow(savedCreateInfo.window)){
        impl->lastError = "Cannot recover DirectX 12 because its window no longer exists.";
        return false;
    }
    if(savedCreateInfo.width <= 0 || savedCreateInfo.height <= 0){
        RECT clientRect;
        if(GetClientRect(savedCreateInfo.window, &clientRect)){
            const int clientWidth = clientRect.right - clientRect.left;
            const int clientHeight = clientRect.bottom - clientRect.top;
            if(clientWidth > 0 && clientHeight > 0){
                savedCreateInfo.width = clientWidth;
                savedCreateInfo.height = clientHeight;
            }
        }
    }
    if(savedCreateInfo.width <= 0 || savedCreateInfo.height <= 0){
        impl->lastError = "Cannot recover DirectX 12 while the renderer window has no drawable client area.";
        return false;
    }

    shutdown();
    if(!initialize(savedCreateInfo)){
        // initialize() preserves its detailed failure text for the caller.
        // Keep the backend marked unavailable so resume/BeginScene can retry
        // recovery rather than treating a failed rebuild as a healthy device.
        impl->deviceLost = true;
        return false;
    }
    impl->lastError.clear();
    return true;
}

bool gxRendererDX12::beginFrame(){
    if(!impl || !impl->initialized || impl->deviceLost || impl->suspended) return false;
    // Blitz3D can render several cameras before one Flip. Reuse the active
    // command list so later cameras and the 2D overlay share one backbuffer.
    if(impl->frameOpen) return true;
    if(impl->frameSubmitted){
        impl->lastError = "The previous DirectX 12 frame has not been presented.";
        return false;
    }
    LARGE_INTEGER profilerWaitStart,profilerWaitEnd;
    QueryPerformanceCounter(&profilerWaitStart);
    if(!impl->waitForFrame(impl->frameIndex)) return false;
    QueryPerformanceCounter(&profilerWaitEnd);
    if(impl->profilerAvailable){
        impl->profilerFenceWaitMs[impl->frameIndex]=impl->profilerElapsedMs(profilerWaitStart,profilerWaitEnd);
        // The readback range is safe only after waitForFrame() has completed.
        impl->consumeProfilerFrame(impl->frameIndex);
        memset(&impl->profilerFrameStats[impl->frameIndex],0,sizeof(impl->profilerFrameStats[impl->frameIndex]));
        QueryPerformanceCounter(&impl->profilerFrameStart[impl->frameIndex]);
    }
    // This frame slot is now GPU-idle: reclaim replaced/destroyed mesh versions
    // and reset its upload ring before recording new commands.
    impl->releaseRetiredMeshBuffers(impl->frameIndex);
    impl->purgeReleasedMeshCaches(impl->frameIndex);
    impl->frameUploadArenas[impl->frameIndex].cursor=0;
    impl->purgePendingRenderTargets();
    impl->activeRenderTargetId=0;
    impl->activeRenderTargetCanvas=0;
    impl->activeRenderWidth=impl->width;
    impl->activeRenderHeight=impl->height;
    impl->overlayActive=false;
    impl->overlayPrepared=false;
    impl->cameraViewCaptured=false;
    impl->queuedSceneDraws.clear();
    impl->shadowPassActive=false;
    impl->godRaysSourceCaptured=false;
    if(impl->postFXSettings.godRays3[1]<0.5f) impl->postFXSettings.godRays2[2]=0.0f;
    impl->cameraMotionX=impl->cameraMotionY=impl->cameraZoomMotion=0.0f;
    // This transient descriptor arena is reused only after waitForFrame()
    // confirms that no queued draw from this frame slot can still reference it.
    impl->transientTextureDescriptorCursor[impl->frameIndex]=
        GX_DX12_TRANSIENT_DESCRIPTOR_BASE+impl->frameIndex*GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME;
    for(std::map<unsigned long long,gxDX12TextureEntry>::iterator texture=impl->textureCache.begin();
        texture!=impl->textureCache.end();++texture){
        texture->second.frames[impl->frameIndex].usedThisFrame=false;
    }
    impl->activeTextureStageCount=0;
    impl->activeRenderFeatures=0;
    for(int stage=0;stage<8;++stage) impl->activeTextureStages[stage]=gxDX12TextureStage();
    impl->releaseFrameMeshBuffers(impl->frameIndex);
    impl->frameTextureUploads[impl->frameIndex].clear();
    impl->frameDynamicResources[impl->frameIndex].clear();
    impl->frameTransientTextures[impl->frameIndex].clear();

    HRESULT result = impl->commandAllocators[impl->frameIndex]->Reset();
    if(FAILED(result)){
        impl->setError("ID3D12CommandAllocator::Reset", result);
        return false;
    }
    result = impl->commandList->Reset(impl->commandAllocators[impl->frameIndex].Get(), 0);
    impl->resetGraphicsStateCache();
    if(FAILED(result)){
        impl->setError("ID3D12GraphicsCommandList::Reset", result);
        return false;
    }

    D3D12_RESOURCE_BARRIER barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    if(impl->depthBuffer && impl->depthState!=D3D12_RESOURCE_STATE_DEPTH_WRITE){
        barrier.Transition.pResource=impl->depthBuffer.Get();
        barrier.Transition.StateBefore=impl->depthState;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        impl->recordResourceBarrier(1,&barrier);
        impl->depthState=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    }
    barrier.Transition.pResource = impl->hdrSceneTargets[impl->frameIndex].Get();
    barrier.Transition.StateBefore = impl->hdrSceneStates[impl->frameIndex];
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    impl->recordResourceBarrier(1, &barrier);
    impl->hdrSceneStates[impl->frameIndex]=D3D12_RESOURCE_STATE_RENDER_TARGET;
    // Do not bind or write the SSR material attachment unless SSR is active.
    // This gives the disabled path a true single-target HDR pipeline and
    // removes the extra MRT write from every scene draw.
    impl->ssrMaterialWriteActive=impl->postFXEnabled && (impl->postFXSettings.ssr0[0]>=0.5f);
    if(impl->ssrMaterialWriteActive){
        barrier.Transition.pResource=impl->ssrMaterialTargets[impl->frameIndex].Get();
        barrier.Transition.StateBefore=impl->ssrMaterialStates[impl->frameIndex];
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        impl->recordResourceBarrier(1,&barrier);
        impl->ssrMaterialStates[impl->frameIndex]=D3D12_RESOURCE_STATE_RENDER_TARGET;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2];
    rtvs[0]=impl->currentRTV();
    rtvs[1]=impl->currentMaterialRTV();
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = impl->dsvHeap->GetCPUDescriptorHandleForHeapStart();
    if(impl->ssrMaterialWriteActive) impl->commandList->OMSetRenderTargets(2,rtvs,FALSE,&dsv);
    else impl->commandList->OMSetRenderTargets(1,&rtvs[0],FALSE,&dsv);

    D3D12_VIEWPORT viewport;
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = (FLOAT)impl->width;
    viewport.Height = (FLOAT)impl->height;
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    impl->activeViewport=viewport;
    impl->commandList->RSSetViewports(1, &viewport);

    D3D12_RECT scissor;
    scissor.left = 0;
    scissor.top = 0;
    scissor.right = (LONG)impl->width;
    scissor.bottom = (LONG)impl->height;
    impl->activeScissor=scissor;
    impl->commandList->RSSetScissorRects(1, &scissor);

    const FLOAT clearColor[4] = {0.025f, 0.035f, 0.050f, 1.0f};
    impl->commandList->ClearRenderTargetView(rtvs[0], clearColor, 0, 0);
    if(impl->ssrMaterialWriteActive){
        const FLOAT clearMaterial[4]={1.0f,0.0f,0.0f,0.0f};
        impl->commandList->ClearRenderTargetView(rtvs[1],clearMaterial,0,0);
    }
    impl->commandList->ClearDepthStencilView(
        dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, 0);

    // GPU stage 0: begin scene rendering after the frame's target clears.
    impl->writeProfilerTimestamp(impl->frameIndex,GX_DX12_PROFILE_SCENE_BEGIN);
    // Optional diagnostic cube draw for renderer bring-up. Normal BlitzDX
    // sessions submit their actual gxMesh geometry through gxScene::render().
    if(impl->drawTestPattern) impl->drawIndexedCube();

    impl->frameOpen = true;
    return true;
}

bool gxRendererDX12::endFrame(){
    if(!impl || !impl->initialized || !impl->frameOpen) return false;
    if(!flushScene()) return false;
    // A selected offscreen camera target is returned to shader-resource state
    // before the HDR display image is post-processed and copied to the swapchain.
    if(impl->activeRenderTargetId && !endRenderTarget()) return false;
    if(impl->overlayActive && !impl->activateSceneAfterOverlay()) return false;

    const UINT frame=impl->frameIndex;
    const UINT previousFrame=(frame+1u)%GX_DX12_FRAME_COUNT;
    LARGE_INTEGER profilerPostFXStart;
    if(impl->profilerAvailable) QueryPerformanceCounter(&profilerPostFXStart);
    impl->writeProfilerTimestamp(frame,GX_DX12_PROFILE_SCENE_END);
    if(!impl->hdrSceneTargets[frame] ||
       impl->hdrSceneStates[frame]!=D3D12_RESOURCE_STATE_RENDER_TARGET){
        impl->lastError="The active DX12 HDR scene target is missing or in an invalid resource state.";
        return false;
    }

    D3D12_RESOURCE_BARRIER barrier;
    memset(&barrier,0,sizeof(barrier));
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=impl->hdrSceneTargets[frame].Get();
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    impl->recordResourceBarrier(1,&barrier);
    impl->hdrSceneStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    if(impl->depthBuffer && impl->depthState==D3D12_RESOURCE_STATE_DEPTH_WRITE){
        barrier.Transition.pResource=impl->depthBuffer.Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        impl->recordResourceBarrier(1,&barrier);
        impl->depthState=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }
    if(impl->ssrMaterialTargets[frame] && impl->ssrMaterialStates[frame]==D3D12_RESOURCE_STATE_RENDER_TARGET){
        barrier.Transition.pResource=impl->ssrMaterialTargets[frame].Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        impl->recordResourceBarrier(1,&barrier);
        impl->ssrMaterialStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }
    if(impl->overlayPrepared && impl->overlayStates[frame]!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE){
        impl->lastError="The DX12 2D overlay did not return to shader-readable state before compositing.";
        return false;
    }
    if(!impl->ssrHistoryTargets[frame] || !impl->ssrHistoryMetaTargets[frame] ||
       impl->ssrHistoryStates[frame]!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE ||
       impl->ssrHistoryMetaStates[frame]!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE ||
       !impl->ssrHistoryTargets[previousFrame] || !impl->ssrHistoryMetaTargets[previousFrame] ||
       impl->ssrHistoryStates[previousFrame]!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE ||
       impl->ssrHistoryMetaStates[previousFrame]!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE){
        impl->lastError="The DX12 SSR temporal history targets are missing or not shader-readable.";
        return false;
    }

    UINT dirtDescriptor2D=0,dirtDescriptorCube=1;
    const bool hasDirtTexture=(impl->postFXDirtTexture!=0 && impl->postFXSettings.bloomExtra[1]>0.0001f && impl->postFXSettings.bloom0[0]>0.0001f);
    if(hasDirtTexture && !impl->ensureTexture(impl->postFXDirtTexture,&dirtDescriptor2D,&dirtDescriptorCube)) return false;
    UINT probeDescriptor2D=0,probeDescriptorCube=1;
    const bool hasSSRProbe=(impl->postFXSSRProbeTexture!=0 &&
        (impl->postFXSSRProbeTexture->getFlags()&gxCanvas::CANVAS_TEX_CUBE)!=0);
    if(hasSSRProbe && !impl->ensureTexture(impl->postFXSSRProbeTexture,&probeDescriptor2D,&probeDescriptorCube)) return false;

    gxDX12PostFXConstants constants=impl->postFXSettings;
    // If the script enabled SSR after beginFrame(), the MRT was not populated
    // for the already-recorded draws. Defer SSR until the next complete frame.
    if(!impl->ssrMaterialWriteActive) constants.ssr0[0]=0.0f;
    if(!impl->postFXEnabled){
        constants.hdr0[0]=0.0f; constants.bloom0[0]=0.0f;
        constants.vignette0[0]=0.0f; constants.chromatic0[0]=0.0f; constants.fxaa[0]=0.0f;
        constants.dof0[0]=0.0f; constants.motion0[0]=0.0f; constants.ssr0[0]=0.0f;
    }
    constants.screen[0]=1.0f/(FLOAT)impl->width;
    constants.screen[1]=1.0f/(FLOAT)impl->height;
    constants.screen[2]=(FLOAT)impl->width/(FLOAT)impl->height;
    constants.screen[3]=(FLOAT)impl->width;

    void *constantMemory=0;
    D3D12_GPU_VIRTUAL_ADDRESS constantsAddress=0;
    const UINT64 constantsBytes=768; // 34 float4 values = 544 bytes, rounded to a 256-byte CBV alignment.
    if(!impl->allocateFrameUpload(constantsBytes,256,&constantMemory,&constantsAddress)) return false;
    constants.motion2[1]=impl->cameraMotionX;
    constants.motion2[2]=impl->cameraMotionY;
    constants.motion2[3]=impl->cameraZoomMotion;
    constants.bloomExtra[2]=hasDirtTexture ? 1.0f : 0.0f;
    constants.ssr2[3]=hasSSRProbe ? 1.0f : 0.0f;
    bool stableHistory=impl->ssrHistoryValid[previousFrame] && impl->havePreviousCameraView && impl->cameraViewCaptured;
    if(stableHistory &&
       (fabsf(constants.ssr2[1]-impl->previousSSRProjectionScaleX)>0.002f ||
        fabsf(constants.ssr2[2]-impl->previousSSRProjectionScaleY)>0.002f))
        stableHistory=false;
    if(stableHistory){
        for(int row=0;row<3 && stableHistory;++row){
            for(int column=0;column<3;++column){
                if(fabsf(impl->currentCameraView[row][column]-impl->previousCameraView[row][column])>0.002f){
                    stableHistory=false;
                    break;
                }
            }
        }
        for(int column=0;column<3 && stableHistory;++column){
            if(fabsf(impl->currentCameraView[3][column]-impl->previousCameraView[3][column])>0.01f)
                stableHistory=false;
        }
    }
    constants.ssr3[0]=stableHistory ? 1.0f : 0.0f;
    constants.ssr3[1]=0.82f;
    if(!impl->godRaysSourceCaptured && constants.godRays3[1]<0.5f)
        constants.godRays2[2]=0.0f;
    bool godRaysHistoryStable=stableHistory && impl->godRaysHistoryValid[previousFrame] &&
        constants.godRays2[2]>0.5f &&
        fabsf(constants.godRays1[2]-impl->previousGodRaysSourceX)<0.008f &&
        fabsf(constants.godRays1[3]-impl->previousGodRaysSourceY)<0.008f &&
        fabsf(constants.godRays2[0]-impl->previousGodRaysResolutionScale)<0.001f;
    constants.godRays2[3]=godRaysHistoryStable ? 1.0f : 0.0f;
    constants.godRays3[0]=0.70f;
    if(!impl->postFXEnabled) constants.godRays0[0]=0.0f;
    memcpy(constantMemory,&constants,sizeof(constants));
    memset((unsigned char*)constantMemory+sizeof(constants),0,
        (size_t)(constantsBytes-sizeof(constants)));

    ID3D12DescriptorHeap *descriptorHeaps[1]={impl->srvHeap.Get()};
    impl->commandList->SetDescriptorHeaps(1,descriptorHeaps);
    impl->commandList->SetGraphicsRootSignature(impl->postFXRootSignature.Get());
    impl->commandList->SetGraphicsRootConstantBufferView(11,constantsAddress);
    impl->commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    sceneSrv.ptr+=(UINT64)(GX_DX12_POSTFX_DESCRIPTOR_BASE+frame*7u)*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE bloomSrv=sceneSrv;
    bloomSrv.ptr+=impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE overlaySrv=sceneSrv;
    overlaySrv.ptr+=(UINT64)2u*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE materialSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    materialSrv.ptr+=(UINT64)(GX_DX12_POSTFX_DESCRIPTOR_BASE+frame*7u+3u)*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE depthSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    depthSrv.ptr+=(UINT64)(GX_DX12_POSTFX_DESCRIPTOR_BASE+GX_DX12_FRAME_COUNT*7u)*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE nullSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE dirtSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    dirtSrv.ptr+=(UINT64)dirtDescriptor2D*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE historySrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    historySrv.ptr+=(UINT64)(GX_DX12_POSTFX_DESCRIPTOR_BASE+previousFrame*7u+4u)*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE historyMetaSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    historyMetaSrv.ptr+=(UINT64)(GX_DX12_POSTFX_DESCRIPTOR_BASE+previousFrame*7u+5u)*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE previousGodRaysSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    previousGodRaysSrv.ptr+=(UINT64)(GX_DX12_POSTFX_DESCRIPTOR_BASE+previousFrame*7u+6u)*impl->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE currentGodRaysSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    currentGodRaysSrv.ptr+=(UINT64)(GX_DX12_POSTFX_DESCRIPTOR_BASE+frame*7u+6u)*impl->srvDescriptorSize;

    const bool bloomEnabled=impl->postFXEnabled && impl->postFXSettings.bloom0[0]>0.0001f;
    impl->writeProfilerTimestamp(frame,GX_DX12_PROFILE_BLOOM_BEGIN);
    if(bloomEnabled){
        if(!impl->bloomTargets[frame] ||
           impl->bloomStates[frame]!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE){
            impl->lastError="The DX12 bloom target is missing or not shader-readable before its blur pass.";
            return false;
        }
        barrier.Transition.pResource=impl->bloomTargets[frame].Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
        impl->recordResourceBarrier(1,&barrier);
        impl->bloomStates[frame]=D3D12_RESOURCE_STATE_RENDER_TARGET;

        D3D12_CPU_DESCRIPTOR_HANDLE bloomRTV=impl->rtvHeap->GetCPUDescriptorHandleForHeapStart();
        bloomRTV.ptr+=(SIZE_T)(GX_DX12_FRAME_COUNT*2u+frame)*(SIZE_T)impl->rtvDescriptorSize;
        impl->commandList->OMSetRenderTargets(1,&bloomRTV,FALSE,0);
        D3D12_VIEWPORT bloomViewport;
        bloomViewport.TopLeftX=0.0f; bloomViewport.TopLeftY=0.0f;
        bloomViewport.Width=(FLOAT)((impl->width+1u)/2u);
        bloomViewport.Height=(FLOAT)((impl->height+1u)/2u);
        bloomViewport.MinDepth=0.0f; bloomViewport.MaxDepth=1.0f;
        impl->commandList->RSSetViewports(1,&bloomViewport);
        D3D12_RECT bloomScissor;
        bloomScissor.left=0; bloomScissor.top=0;
        bloomScissor.right=(LONG)((impl->width+1u)/2u);
        bloomScissor.bottom=(LONG)((impl->height+1u)/2u);
        impl->commandList->RSSetScissorRects(1,&bloomScissor);
        impl->commandList->SetGraphicsRootDescriptorTable(0,sceneSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(1,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(2,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(3,depthSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(4,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(5,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(6,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(7,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(8,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(9,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(10,nullSrv);
        impl->commandList->SetGraphicsRootConstantBufferView(11,constantsAddress);
        impl->bindPipeline(impl->postFXBloomPipelineState.Get());
        impl->commandList->DrawInstanced(3,1,0,0);

        barrier.Transition.pResource=impl->bloomTargets[frame].Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        impl->recordResourceBarrier(1,&barrier);
        impl->bloomStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }

    impl->writeProfilerTimestamp(frame,GX_DX12_PROFILE_BLOOM_END);
    const bool godRaysEnabled=impl->postFXEnabled && constants.godRays0[0]>=0.5f &&
        constants.godRays2[2]>=0.5f && constants.godRays0[1]>0.0001f;
    impl->writeProfilerTimestamp(frame,GX_DX12_PROFILE_RAYS_BEGIN);
    if(godRaysEnabled){
        if(!impl->godRaysTargets[frame] ||
           impl->godRaysStates[frame]!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE){
            impl->lastError="The DX12 God Rays history target is missing or not shader-readable before its scattering pass.";
            return false;
        }
        barrier.Transition.pResource=impl->godRaysTargets[frame].Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
        impl->recordResourceBarrier(1,&barrier);
        impl->godRaysStates[frame]=D3D12_RESOURCE_STATE_RENDER_TARGET;

        D3D12_CPU_DESCRIPTOR_HANDLE godRaysRTV=impl->rtvHeap->GetCPUDescriptorHandleForHeapStart();
        godRaysRTV.ptr+=(SIZE_T)(GX_DX12_FRAME_COUNT*7u+frame)*(SIZE_T)impl->rtvDescriptorSize;
        impl->commandList->OMSetRenderTargets(1,&godRaysRTV,FALSE,0);

        const FLOAT resolutionScale=constants.godRays2[0];
        const UINT rayWidth=(UINT)fmaxf(1.0f,floorf((FLOAT)impl->width*resolutionScale+0.5f));
        const UINT rayHeight=(UINT)fmaxf(1.0f,floorf((FLOAT)impl->height*resolutionScale+0.5f));
        D3D12_VIEWPORT raysViewport;
        raysViewport.TopLeftX=0.0f; raysViewport.TopLeftY=0.0f;
        raysViewport.Width=(FLOAT)rayWidth; raysViewport.Height=(FLOAT)rayHeight;
        raysViewport.MinDepth=0.0f; raysViewport.MaxDepth=1.0f;
        impl->commandList->RSSetViewports(1,&raysViewport);
        D3D12_RECT raysScissor;
        raysScissor.left=0; raysScissor.top=0;
        raysScissor.right=(LONG)rayWidth; raysScissor.bottom=(LONG)rayHeight;
        impl->commandList->RSSetScissorRects(1,&raysScissor);

        impl->commandList->SetGraphicsRootDescriptorTable(0,sceneSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(1,bloomEnabled ? bloomSrv : nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(2,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(3,depthSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(4,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(5,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(6,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(7,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(8,nullSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(9,previousGodRaysSrv);
        impl->commandList->SetGraphicsRootDescriptorTable(10,nullSrv);
        impl->commandList->SetGraphicsRootConstantBufferView(11,constantsAddress);
        impl->bindPipeline(impl->postFXGodRaysPipelineState.Get());
        impl->commandList->DrawInstanced(3,1,0,0);

        barrier.Transition.pResource=impl->godRaysTargets[frame].Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        impl->recordResourceBarrier(1,&barrier);
        impl->godRaysStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        impl->godRaysHistoryValid[frame]=true;
    }else{
        impl->godRaysHistoryValid[frame]=false;
    }

    impl->writeProfilerTimestamp(frame,GX_DX12_PROFILE_RAYS_END);
    impl->profilerGodRaysEnabled[frame]=godRaysEnabled;
    impl->profilerBloomEnabled[frame]=bloomEnabled;
    impl->profilerRayResolution[frame]=constants.godRays2[0]*100.0f;
    impl->profilerRaySamples[frame]=(UINT)(constants.godRays2[1]+0.5f);

    impl->writeProfilerTimestamp(frame,GX_DX12_PROFILE_COMPOSITE_BEGIN);
    ID3D12Resource *backBuffer=impl->renderTargets[frame].Get();
    if(!backBuffer){ impl->lastError="The active DX12 swapchain backbuffer is unavailable for post-processing."; return false; }

    // The current slot becomes the new temporal history while the opposite
    // slot remains read-only for this composite pass.
    barrier.Transition.pResource=impl->ssrHistoryTargets[frame].Get();
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
    impl->recordResourceBarrier(1,&barrier);
    impl->ssrHistoryStates[frame]=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.pResource=impl->ssrHistoryMetaTargets[frame].Get();
    impl->recordResourceBarrier(1,&barrier);
    impl->ssrHistoryMetaStates[frame]=D3D12_RESOURCE_STATE_RENDER_TARGET;

    // Composite to the actual swapchain backbuffer. The mesh/2D scene and
    // optional bloom were kept in linear floating-point targets until here.
    barrier.Transition.pResource=backBuffer;
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
    impl->recordResourceBarrier(1,&barrier);
    D3D12_CPU_DESCRIPTOR_HANDLE backBufferRTV=impl->rtvHeap->GetCPUDescriptorHandleForHeapStart();
    backBufferRTV.ptr+=(SIZE_T)frame*(SIZE_T)impl->rtvDescriptorSize;
    D3D12_CPU_DESCRIPTOR_HANDLE compositeRTVs[3];
    compositeRTVs[0]=backBufferRTV;
    compositeRTVs[1]=impl->rtvHeap->GetCPUDescriptorHandleForHeapStart();
    compositeRTVs[1].ptr+=(SIZE_T)(GX_DX12_FRAME_COUNT*5u+frame)*(SIZE_T)impl->rtvDescriptorSize;
    compositeRTVs[2]=impl->rtvHeap->GetCPUDescriptorHandleForHeapStart();
    compositeRTVs[2].ptr+=(SIZE_T)(GX_DX12_FRAME_COUNT*6u+frame)*(SIZE_T)impl->rtvDescriptorSize;
    impl->commandList->OMSetRenderTargets(3,compositeRTVs,FALSE,0);
    D3D12_VIEWPORT displayViewport;
    displayViewport.TopLeftX=0.0f; displayViewport.TopLeftY=0.0f;
    displayViewport.Width=(FLOAT)impl->width; displayViewport.Height=(FLOAT)impl->height;
    displayViewport.MinDepth=0.0f; displayViewport.MaxDepth=1.0f;
    impl->commandList->RSSetViewports(1,&displayViewport);
    D3D12_RECT displayScissor;
    displayScissor.left=0; displayScissor.top=0;
    displayScissor.right=(LONG)impl->width; displayScissor.bottom=(LONG)impl->height;
    impl->commandList->RSSetScissorRects(1,&displayScissor);
    impl->commandList->SetGraphicsRootDescriptorTable(0,sceneSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(1,bloomEnabled ? bloomSrv : nullSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(2,hasDirtTexture ? dirtSrv : nullSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(3,depthSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(4,(!impl->postFXInclude2D && impl->overlayPrepared) ? overlaySrv : nullSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(5,materialSrv);
    D3D12_GPU_DESCRIPTOR_HANDLE probeSrv=impl->srvHeap->GetGPUDescriptorHandleForHeapStart();
    probeSrv.ptr+=(UINT64)(hasSSRProbe?probeDescriptorCube:1u)*impl->srvDescriptorSize;
    impl->commandList->SetGraphicsRootDescriptorTable(6,probeSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(7,historySrv);
    impl->commandList->SetGraphicsRootDescriptorTable(8,historyMetaSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(9,nullSrv);
    impl->commandList->SetGraphicsRootDescriptorTable(10,godRaysEnabled ? currentGodRaysSrv : nullSrv);
    impl->commandList->SetGraphicsRootConstantBufferView(11,constantsAddress);
    impl->bindPipeline(impl->postFXCompositePipelineState.Get());
    impl->commandList->DrawInstanced(3,1,0,0);
    impl->writeProfilerTimestamp(frame,GX_DX12_PROFILE_COMPOSITE_END);

    barrier.Transition.pResource=impl->ssrHistoryTargets[frame].Get();
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    impl->recordResourceBarrier(1,&barrier);
    impl->ssrHistoryStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.pResource=impl->ssrHistoryMetaTargets[frame].Get();
    impl->recordResourceBarrier(1,&barrier);
    impl->ssrHistoryMetaStates[frame]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    barrier.Transition.pResource=backBuffer;
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PRESENT;
    impl->recordResourceBarrier(1,&barrier);
    if(impl->profilerAvailable){
        LARGE_INTEGER profilerPostFXEnd;
        QueryPerformanceCounter(&profilerPostFXEnd);
        impl->profilerFrameStats[frame].postFXCpuMs+=impl->profilerElapsedMs(profilerPostFXStart,profilerPostFXEnd);
        impl->profilerFrameStats[frame].constantBufferBytes+=constantsBytes;
    }

    impl->resolveProfilerTimestamps(frame);

    HRESULT result = impl->commandList->Close();
    if(FAILED(result)){
        impl->setError("ID3D12GraphicsCommandList::Close", result);
        impl->frameOpen = false;
        return false;
    }

    if(impl->cameraViewCaptured){
        memcpy(impl->previousCameraView,impl->currentCameraView,sizeof(impl->previousCameraView));
        impl->previousSSRProjectionScaleX=impl->postFXSettings.ssr2[1];
        impl->previousSSRProjectionScaleY=impl->postFXSettings.ssr2[2];
        impl->havePreviousCameraView=true;
    }
    if(constants.godRays2[2]>0.5f){
        impl->previousGodRaysSourceX=constants.godRays1[2];
        impl->previousGodRaysSourceY=constants.godRays1[3];
        impl->previousGodRaysResolutionScale=constants.godRays2[0];
    }
    ID3D12CommandList *lists[1] = {impl->commandList.Get()};
    impl->commandQueue->ExecuteCommandLists(1, lists);
    if(impl->profilerAvailable){
        LARGE_INTEGER profilerBuildEnd;
        QueryPerformanceCounter(&profilerBuildEnd);
        impl->profilerCpuBuildMs[frame]=impl->profilerElapsedMs(impl->profilerFrameStart[frame],profilerBuildEnd);
        impl->profilerFramePending[frame]=true;
    }
    impl->ssrHistoryValid[impl->frameIndex]=true;
    impl->frameOpen = false;
    impl->frameSubmitted = true;
    return true;
}

void gxRendererDX12::setViewport(int x,int y,int width,int height){
    if(!impl || !impl->frameOpen || !impl->commandList || width<=0 || height<=0) return;
    D3D12_VIEWPORT viewport;
    viewport.TopLeftX=(FLOAT)x;
    viewport.TopLeftY=(FLOAT)y;
    viewport.Width=(FLOAT)width;
    viewport.Height=(FLOAT)height;
    viewport.MinDepth=0.0f;
    viewport.MaxDepth=1.0f;
    impl->activeViewport=viewport;
    impl->commandList->RSSetViewports(1,&viewport);
    D3D12_RECT scissor;
    scissor.left=x; scissor.top=y;
    scissor.right=x+width; scissor.bottom=y+height;
    impl->activeScissor=scissor;
    impl->commandList->RSSetScissorRects(1,&scissor);
}

void gxRendererDX12::setLighting(const float ambient[3],const gxDX12Light *lights,int lightCount){
    if(!impl || !ambient) return;
    for(int i=0;i<3;++i) impl->ambientColor[i]=(ambient[i]<0.0f)?0.0f:((ambient[i]>1.0f)?1.0f:ambient[i]);
    impl->lightCount=(UINT)((lightCount<0)?0:((lightCount>8)?8:lightCount));
    memset(impl->lights,0,sizeof(impl->lights));
    for(UINT i=0;i<impl->lightCount;++i){
        if(!lights) break;
        impl->lights[i]=lights[i];
        if(impl->lights[i].type<0 || impl->lights[i].type>2) impl->lights[i].type=0;
        for(int channel=0;channel<3;++channel){
            FLOAT *values[2]={&impl->lights[i].diffuse[channel],&impl->lights[i].specular[channel]};
            for(int value=0;value<2;++value){
                if(values[value][0]<0.0f) values[value][0]=0.0f;
                if(values[value][0]>1.0f) values[value][0]=1.0f;
            }
        }
    }
}

void gxRendererDX12::setMaterial(const float color[3],float alpha,float shininess,float roughness,float metallic){
    if(!impl || !color) return;
    for(int i=0;i<3;++i) impl->materialColor[i]=(color[i]<0.0f)?0.0f:((color[i]>1.0f)?1.0f:color[i]);
    impl->materialColor[3]=(alpha<0.0f)?0.0f:((alpha>1.0f)?1.0f:alpha);
    impl->materialShininess=(shininess<0.0f)?0.0f:shininess;
    impl->materialRoughness=(roughness<0.0f)?0.0f:((roughness>1.0f)?1.0f:roughness);
    impl->materialMetallic=(metallic<0.0f)?0.0f:((metallic>1.0f)?1.0f:metallic);
}

void gxRendererDX12::setFog(int mode,const float color[3],float start,float end,float density){
    if(!impl || !color) return;
    if(mode<0 || mode>3) mode=0;
    impl->fogMode=mode;
    for(int i=0;i<3;++i) impl->fogColor[i]=(color[i]<0.0f)?0.0f:((color[i]>1.0f)?1.0f:color[i]);
    impl->fogStart=start;
    impl->fogEnd=end;
    impl->fogDensity=(density<0.0f)?0.0f:density;
}

namespace {
static FLOAT gxClampPostFXValue(FLOAT value,FLOAT minimum,FLOAT maximum){
    if(!(value>minimum)) return minimum;
    if(value>maximum) return maximum;
    return value;
}
}

void gxRendererDX12::setPostFXHDR(float intensity){
    if(!impl) return;
    impl->postFXSettings.hdr0[0]=gxClampPostFXValue(intensity,0.0f,8.0f);
    impl->postFXEnabled=true;
}

void gxRendererDX12::setPostFXBloom(float intensity,float threshold){
    if(!impl) return;
    impl->postFXSettings.bloom0[0]=gxClampPostFXValue(intensity,0.0f,4.0f);
    impl->postFXSettings.bloom0[1]=gxClampPostFXValue(threshold,0.0f,32.0f);
    impl->postFXEnabled=true;
}

void gxRendererDX12::setPostFXVignette(float intensity){
    if(!impl) return;
    impl->postFXSettings.vignette0[0]=gxClampPostFXValue(intensity,0.0f,1.0f);
    impl->postFXEnabled=true;
}

void gxRendererDX12::setPostFXChromaticAberration(float intensityPixels){
    if(!impl) return;
    impl->postFXSettings.chromatic0[0]=gxClampPostFXValue(intensityPixels,0.0f,32.0f);
    impl->postFXEnabled=true;
}

void gxRendererDX12::setPostFXParameter(int parameter,float a,float b,float c,float d){
    if(!impl) return;
    gxDX12PostFXConstants &p=impl->postFXSettings;
    switch(parameter){
    case 1: p.hdr0[1]=gxClampPostFXValue(a,0.0f,4.0f); break;
    case 2: p.hdr0[2]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 3: p.hdr0[3]=gxClampPostFXValue(a,0.1f,32.0f); break;
    case 4: p.hdr1[0]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 5: p.hdr1[1]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 6: p.hdr1[2]=gxClampPostFXValue(a,0.0f,3.0f); break;
    case 7: p.hdr1[3]=(a<-1.0f)?-1.0f:((a>1.0f)?1.0f:a); break;
    case 8: p.hdrWhiteBalance[0]=gxClampPostFXValue(a,0.0f,2.0f); p.hdrWhiteBalance[1]=gxClampPostFXValue(b,0.0f,2.0f); p.hdrWhiteBalance[2]=gxClampPostFXValue(c,0.0f,2.0f); break;
    case 9: p.hdrTint[0]=gxClampPostFXValue(a,0.0f,2.0f); p.hdrTint[1]=gxClampPostFXValue(b,0.0f,2.0f); p.hdrTint[2]=gxClampPostFXValue(c,0.0f,2.0f); break;
    case 10: p.bloom0[2]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 11: p.bloom0[3]=gxClampPostFXValue(a,0.25f,8.0f); break;
    case 12: p.bloomTintClamp[0]=gxClampPostFXValue(a,0.0f,4.0f); p.bloomTintClamp[1]=gxClampPostFXValue(b,0.0f,4.0f); p.bloomTintClamp[2]=gxClampPostFXValue(c,0.0f,4.0f); break;
    case 13: p.bloomTintClamp[3]=gxClampPostFXValue(a,0.1f,64.0f); break;
    case 14: p.bloomExtra[1]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 15: p.bloomExtra[0]=gxClampPostFXValue(a,0.0f,4.0f); break;
    case 16: p.vignette0[1]=gxClampPostFXValue(a,0.0f,1.5f); break;
    case 17: p.vignette0[2]=gxClampPostFXValue(a,0.001f,1.0f); break;
    case 18: p.vignette0[3]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 19: p.vignette1[0]=gxClampPostFXValue(a,0.0f,1.0f); p.vignette1[1]=gxClampPostFXValue(b,0.0f,1.0f); break;
    case 20: p.vignetteColor[0]=gxClampPostFXValue(a/255.0f,0.0f,1.0f); p.vignetteColor[1]=gxClampPostFXValue(b/255.0f,0.0f,1.0f); p.vignetteColor[2]=gxClampPostFXValue(c/255.0f,0.0f,1.0f); break;
    case 21: p.vignette1[2]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 22: p.chromatic0[1]=gxClampPostFXValue(a,0.0f,0.99f); break;
    case 23: p.chromatic0[2]=gxClampPostFXValue(a,0.1f,8.0f); break;
    case 24: p.chromatic0[3]=a*0.017453292519943295f; p.chromatic1[0]=(b<0.5f)?0.0f:1.0f; break;
    case 25: p.chromatic1[1]=gxClampPostFXValue(a,1.0f,8.0f); break;
    case 26: p.chromatic1[2]=gxClampPostFXValue(a,0.0f,2.0f); p.chromatic1[3]=gxClampPostFXValue(b,0.0f,2.0f); p.chromatic2[0]=gxClampPostFXValue(c,0.0f,2.0f); break;
    case 27: p.fxaa[0]=(a>=0.5f)?1.0f:0.0f; break;
    case 28: p.fxaa[1]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 29: p.fxaa[2]=gxClampPostFXValue(a,0.001f,0.5f); p.fxaa[3]=gxClampPostFXValue(b,0.001f,0.25f); break;
    case 30: p.dof0[0]=(a>=0.5f)?1.0f:0.0f; p.dof0[1]=gxClampPostFXValue(b,0.0f,5.0f); break;
    case 31: p.dof0[2]=gxClampPostFXValue(a,0.1f,100000.0f); p.dof0[3]=gxClampPostFXValue(b,0.7f,32.0f); break;
    case 32: p.dof1[0]=(a>=0.5f)?1.0f:0.0f; p.dof1[1]=gxClampPostFXValue(b,0.0f,1.0f); p.dof1[2]=gxClampPostFXValue(c,0.0f,1.0f); p.dof1[3]=gxClampPostFXValue(d,0.0f,5.0f); break;
    case 33: p.dof2[0]=gxClampPostFXValue(a,0.0f,8.0f); p.dof2[1]=gxClampPostFXValue(b,0.0f,48.0f); break;
    case 34: p.dof2[2]=gxClampPostFXValue(a,0.0f,5.0f); p.dof2[3]=gxClampPostFXValue(b,0.0f,5.0f); break;
    case 35: p.dof3[0]=gxClampPostFXValue(a,0.0f,8.0f); p.dof3[1]=gxClampPostFXValue(b,0.0f,64.0f); break;
    case 36: p.dof3[2]=gxClampPostFXValue((FLOAT)(int)a,3.0f,12.0f); break;
    case 37: p.dof3[3]=gxClampPostFXValue(a,0.0f,2.0f); break;
    case 38: p.motion0[0]=(a>=0.5f)?1.0f:0.0f; p.motion0[1]=gxClampPostFXValue(b,0.0f,5.0f); break;
    case 39: p.motion0[2]=gxClampPostFXValue(a,0.0f,360.0f); break;
    case 40: p.motion0[3]=gxClampPostFXValue((FLOAT)(int)a,2.0f,16.0f); break;
    case 41: p.motion1[0]=gxClampPostFXValue(a,0.0f,128.0f); break;
    case 42: p.motion1[1]=gxClampPostFXValue(a,0.0f,4.0f); break;
    case 43: p.motion1[2]=gxClampPostFXValue(a,0.0f,4.0f); break;
    case 44: p.motion1[3]=gxClampPostFXValue(a,0.0f,0.99f); p.motion2[0]=gxClampPostFXValue(b,p.motion1[3]+0.001f,1.0f); break;
    case 45: impl->postFXInclude2D=(a>=0.5f); return;
    case 46: p.ssr0[0]=(a>=0.5f)?1.0f:0.0f; p.ssr0[1]=gxClampPostFXValue(b,0.0f,4.0f); break;
    case 47: p.ssr0[2]=gxClampPostFXValue(a,0.1f,500.0f); break;
    case 48: p.ssr0[3]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 49: p.ssr1[0]=gxClampPostFXValue((FLOAT)(int)a,4.0f,64.0f); p.ssr1[1]=gxClampPostFXValue((FLOAT)(int)b,0.0f,12.0f); break;
    case 50: p.ssr1[2]=gxClampPostFXValue(a,0.001f,10.0f); break;
    case 51: p.ssr1[3]=gxClampPostFXValue(a,0.0f,0.5f); break;
    case 52: p.ssr2[0]=gxClampPostFXValue(a,0.0f,4.0f); break;
    case 53: p.godRays0[0]=(a>=0.5f)?1.0f:0.0f; p.godRays0[1]=gxClampPostFXValue(b,0.0f,8.0f); break;
    case 54: p.godRays0[1]=gxClampPostFXValue(a,0.0f,8.0f); break;
    case 55: p.godRays0[2]=gxClampPostFXValue(a,0.0f,4.0f); break;
    case 56: p.godRays0[3]=gxClampPostFXValue(a,0.0f,2.0f); break;
    case 57: p.godRays1[0]=gxClampPostFXValue(a,0.0f,1.0f); break;
    case 58: p.godRays1[1]=gxClampPostFXValue(a,0.0f,2.0f); break;
    case 59: {
        const int quality=(int)gxClampPostFXValue((FLOAT)(int)a,0.0f,6.0f);
        const FLOAT sampleCounts[7]={8.0f,12.0f,20.0f,32.0f,48.0f,64.0f,80.0f};
        p.godRays2[1]=sampleCounts[quality]; p.godRays3[2]=(FLOAT)quality;
        break;
    }
    case 60: p.godRays2[0]=gxClampPostFXValue(a,5.0f,100.0f)*0.01f; break;
    case 61:
        p.godRays3[1]=(c>=0.5f)?1.0f:0.0f;
        if(p.godRays3[1]>=0.5f){
            p.godRays1[2]=gxClampPostFXValue(a,0.0f,1.0f);
            p.godRays1[3]=gxClampPostFXValue(b,0.0f,1.0f);
            p.godRays2[2]=1.0f;
            impl->godRaysSourceCaptured=true;
        }else{
            p.godRays2[2]=0.0f;
            impl->godRaysSourceCaptured=false;
        }
        break;
    case 62:
        p.hdr2[0]=(a>=0.5f)?1.0f:0.0f;
        if(p.hdr2[0]>=0.5f && p.hdr0[0]<=0.0001f) p.hdr0[0]=1.0f;
        break;
    case 63:
        impl->shadowEnabled=(a>=0.5f);
        impl->shadowStrength=gxClampPostFXValue(b,0.0f,1.0f);
        return;
    case 64: impl->shadowDistance=gxClampPostFXValue(a,1.0f,10000.0f); return;
    case 65: impl->shadowCascadeLambda=gxClampPostFXValue(a,0.0f,1.0f); return;
    case 66:
        impl->shadowPCFRadius=gxClampPostFXValue(a,0.25f,4.0f);
        impl->shadowBias=gxClampPostFXValue(b,0.00001f,0.02f);
        return;
    case 67:
        impl->shadowResolution=((int)a>=1024)?1024:(((int)a>=512)?512:256);
        return;
    case 68: p.ssr3[2]=gxClampPostFXValue(a,0.0001f,0.25f); break;
    case 69: p.vignette1[3]=gxClampPostFXValue(a,0.1f,5.0f); break;
    default: return;
    }
    impl->postFXEnabled=true;
}

void gxRendererDX12::setPostFXGodRaysQuality(const char *quality){
    if(!impl || !quality) return;
    std::string name;
    for(const char *p=quality;*p;++p){
        if(*p!=' ' && *p!='\t' && *p!='\r' && *p!='\n') name+=(char)tolower((unsigned char)*p);
    }
    static const char *names[7]={"verylow","low","medium","high","veryhigh","ultra","highultra"};
    for(int i=0;i<7;++i){
        if(name==names[i]){
            setPostFXParameter(59,(FLOAT)i,0.0f,0.0f,0.0f);
            return;
        }
    }
}

void gxRendererDX12::setPostFXGodRaysResolution(const char *percentage){
    if(!impl || !percentage) return;
    char *end=0;
    const FLOAT value=(FLOAT)strtod(percentage,&end);
    if(end==percentage) return;
    while(*end==' ' || *end=='\t') ++end;
    if(*end=='%') ++end;
    while(*end==' ' || *end=='\t' || *end=='\r' || *end=='\n') ++end;
    if(*end!='\0' || value!=value || value>100000.0 || value< -100000.0) return;
    setPostFXParameter(60,value,0.0f,0.0f,0.0f);
}

void gxRendererDX12::setPostFXDirtTexture(gxCanvas *texture){
    if(!impl) return;
    impl->postFXDirtTexture=texture;
    impl->postFXEnabled=true;
}

void gxRendererDX12::setPostFXSSRProbeTexture(gxCanvas *texture){
    if(!impl) return;
    if(texture && !(texture->getFlags()&gxCanvas::CANVAS_TEX_CUBE)){
        impl->lastError="The SSR reflection probe must be a six-face cube texture.";
        return;
    }
    impl->postFXSSRProbeTexture=texture;
    impl->postFXEnabled=true;
}

void gxRendererDX12::setTexture(gxCanvas *canvas,int texStateFlags,int textureBlend){
    gxDX12TextureStage stage;
    stage.canvas=canvas;
    stage.flags=texStateFlags;
    stage.blend=textureBlend;
    setTextureStages(canvas ? &stage : 0,canvas ? 1 : 0);
}

void gxRendererDX12::setTextureStages(const gxDX12TextureStage *stages,int stageCount){
    if(!impl) return;
    if(stageCount<0) stageCount=0;
    if(stageCount>8) stageCount=8;
    if(stageCount>0 && !stages) stageCount=0;
    impl->activeTextureStageCount=stageCount;
    for(int i=0;i<8;++i) impl->activeTextureStages[i]=gxDX12TextureStage();
    for(int i=0;i<stageCount;++i) impl->activeTextureStages[i]=stages[i];
}

void gxRendererDX12::setRenderFeatures(int featureFlags){
    if(impl) impl->activeRenderFeatures=featureFlags;
}

void gxRendererDX12::setRenderMode(int blendMode,bool alphaTest,float alphaReference){
    if(!impl) return;
    // Blitz3D surface blend modes 0..3 map to replace, alpha, multiply and add.
    // Keep any non-zero legacy/unknown mode in the transparent queue and use
    // the closest general-purpose alpha blend rather than accidentally opaque.
    if(blendMode<0 || blendMode>3) blendMode=(blendMode==0)?0:1;
    impl->activeBlendMode=blendMode;
    impl->alphaTestEnabled=alphaTest;
    if(alphaReference<0.0f) alphaReference=0.0f;
    if(alphaReference>1.0f) alphaReference=1.0f;
    impl->alphaReference=alphaReference;
}

void gxRendererDX12::setDepthMode(int depthMode){
    if(!impl) return;
    if(depthMode<0 || depthMode>2) depthMode=0;
    impl->activeDepthMode=depthMode;
}

void gxRendererDX12::clear(float red,float green,float blue,float alpha,bool clearColor,bool clearDepth){
    if(!impl || !impl->frameOpen || !impl->commandList) return;
    if(!impl->queuedSceneDraws.empty() && !flushScene()) return;
    if(!impl->activeRenderTargetId && !impl->activateSceneAfterOverlay()) return;
    if(clearColor){
        const FLOAT color[4]={red,green,blue,alpha};
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=impl->currentRTV();
        impl->commandList->ClearRenderTargetView(rtv,color,0,0);
        if(!impl->activeRenderTargetId){
            const FLOAT clearMaterial[4]={1.0f,0.0f,0.0f,0.0f};
            D3D12_CPU_DESCRIPTOR_HANDLE materialRTV=impl->currentMaterialRTV();
            impl->commandList->ClearRenderTargetView(materialRTV,clearMaterial,0,0);
        }
    }
    if(clearDepth){
        D3D12_CPU_DESCRIPTOR_HANDLE dsv=impl->currentDSV();
        impl->commandList->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1.0f,0,0,0);
    }
}

bool gxRendererDX12::drawMesh(const gxMesh &mesh,int firstVertex,int vertexCount,int firstTriangle,int triangleCount,
                               const float *world,const float *view,const float *projection){
    if(!impl || !impl->initialized || !impl->frameOpen || impl->deviceLost || !world || !view || !projection){
        if(impl) impl->lastError="DX12 mesh drawing requires an active frame and valid transform matrices.";
        return false;
    }
    if(!impl->activeRenderTargetId && !impl->activateSceneAfterOverlay()) return false;
    gxDX12QueuedDraw draw;
    memset(&draw,0,sizeof(draw));
    draw.mesh=&mesh;
    draw.firstVertex=firstVertex; draw.vertexCount=vertexCount;
    draw.firstTriangle=firstTriangle; draw.triangleCount=triangleCount;
    memcpy(draw.world,world,sizeof(draw.world));
    memcpy(draw.view,view,sizeof(draw.view));
    memcpy(draw.projection,projection,sizeof(draw.projection));
    memcpy(draw.ambient,impl->ambientColor,sizeof(draw.ambient));
    memcpy(draw.material,impl->materialColor,sizeof(draw.material));
    draw.shininess=impl->materialShininess;
    draw.roughness=impl->materialRoughness;
    draw.metallic=impl->materialMetallic;
    draw.lightCount=impl->lightCount;
    memcpy(draw.lights,impl->lights,sizeof(draw.lights));
    memcpy(draw.fogColor,impl->fogColor,sizeof(draw.fogColor));
    draw.fogStart=impl->fogStart; draw.fogEnd=impl->fogEnd; draw.fogDensity=impl->fogDensity;
    draw.fogMode=impl->fogMode;
    draw.textureStageCount=impl->activeTextureStageCount;
    memcpy(draw.textureStages,impl->activeTextureStages,sizeof(draw.textureStages));
    draw.renderFeatures=impl->activeRenderFeatures;
    draw.blendMode=impl->activeBlendMode;
    draw.depthMode=impl->activeDepthMode;
    draw.alphaTest=impl->alphaTestEnabled;
    draw.alphaReference=impl->alphaReference;
    draw.viewport=impl->activeViewport;
    draw.scissor=impl->activeScissor;
    impl->queuedSceneDraws.push_back(draw);
    return true;
}

bool gxRendererDX12::drawMeshImmediate(const gxMesh &mesh,int firstVertex,int vertexCount,int firstTriangle,int triangleCount,
                                        const float *world,const float *view,const float *projection){
    if(!impl || !impl->initialized || !impl->frameOpen || impl->deviceLost || !world || !view || !projection){
        if(impl) impl->lastError="DX12 mesh drawing requires an active frame and valid transform matrices.";
        return false;
    }
    LARGE_INTEGER profilerMeshStart;
    const bool profileMesh=impl->profilerAvailable && !impl->shadowPassActive;
    if(profileMesh) QueryPerformanceCounter(&profilerMeshStart);
    if(!impl->activeRenderTargetId && !impl->activateSceneAfterOverlay()) return false;
    if(firstVertex<0 || vertexCount<=0 || firstVertex>mesh.maxVerts() || vertexCount>mesh.maxVerts()-firstVertex ||
       firstTriangle<0 || triangleCount<=0 || firstTriangle>mesh.maxTris() || triangleCount>mesh.maxTris()-firstTriangle){
        impl->lastError="The requested gxMesh draw range is outside the mesh bounds.";
        return false;
    }
    const WORD *indices=mesh.getIndexData();
    if(!indices){ impl->lastError="The gxMesh has no index data."; return false; }
    // setTriangle() validates indices against maxVerts when meshes are built.
    // The common full-mesh draw therefore needs no per-frame O(indexCount)
    // validation pass. Keep the stricter subset check for partial vertex ranges.
    if(firstVertex!=0 || vertexCount!=mesh.maxVerts()){
        for(int i=firstTriangle*3;i<(firstTriangle+triangleCount)*3;++i){
            if(indices[i]>=vertexCount){
                impl->lastError="A triangle index is outside the requested gxMesh vertex range.";
                return false;
            }
        }
    }

    UINT textureDescriptors2D[8];
    UINT textureDescriptorsCube[8];
    for(int stage=0;stage<8;++stage){ textureDescriptors2D[stage]=0; textureDescriptorsCube[stage]=1; }
    for(int stage=0;stage<impl->activeTextureStageCount;++stage){
        gxDX12TextureStage &textureStage=impl->activeTextureStages[stage];
        if(textureStage.canvas && !impl->ensureTexture(textureStage.canvas,&textureDescriptors2D[stage],&textureDescriptorsCube[stage])) return false;
    }
    gxRendererDX12MeshBuffers *buffers=0;
    if(!impl->getOrCreateEngineDrawBuffers(mesh,&buffers)) return false;

    FLOAT worldMatrix[4][4],viewMatrix[4][4],projectionMatrix[4][4];
    FLOAT worldView[4][4],worldViewProjection[4][4];
    memcpy(worldMatrix,world,sizeof(worldMatrix));
    memcpy(viewMatrix,view,sizeof(viewMatrix));
    memcpy(projectionMatrix,projection,sizeof(projectionMatrix));
    if(!impl->activeRenderTargetId && !impl->cameraViewCaptured){
        if(impl->havePreviousCameraView){
            const FLOAT focusDistance=(impl->postFXSettings.dof0[2]>0.1f)?impl->postFXSettings.dof0[2]:15.0f;
            const FLOAT dx=viewMatrix[3][0]-impl->previousCameraView[3][0];
            const FLOAT dy=viewMatrix[3][1]-impl->previousCameraView[3][1];
            const FLOAT dz=viewMatrix[3][2]-impl->previousCameraView[3][2];
            impl->cameraMotionX=-dx*projectionMatrix[0][0]*0.5f/focusDistance;
            impl->cameraMotionY= dy*projectionMatrix[1][1]*0.5f/focusDistance;
            impl->cameraZoomMotion=dz/focusDistance*0.25f;
        }
        memcpy(impl->currentCameraView,viewMatrix,sizeof(impl->currentCameraView));
        memcpy(impl->currentCameraProjection,projectionMatrix,sizeof(impl->currentCameraProjection));
        impl->cameraViewCaptured=true;
        if(!impl->postFXSettings.godRays3[1]){
            int primaryDirectional=-1;
            FLOAT bestSunLuminance=0.0f;
            for(UINT lightIndex=0;lightIndex<impl->lightCount && lightIndex<8;++lightIndex){
                const gxDX12Light &candidate=impl->lights[lightIndex];
                if(candidate.type!=0) continue;
                const FLOAT sunLuminance=0.2126f*candidate.diffuse[0]+0.7152f*candidate.diffuse[1]+0.0722f*candidate.diffuse[2];
                if(sunLuminance>bestSunLuminance){ bestSunLuminance=sunLuminance; primaryDirectional=(int)lightIndex; }
            }
            impl->postFXSettings.godRays2[2]=0.0f;
            if(primaryDirectional>=0){
                const gxDX12Light &sun=impl->lights[primaryDirectional];
                const FLOAT vx=-(sun.direction[0]*viewMatrix[0][0]+sun.direction[1]*viewMatrix[1][0]+sun.direction[2]*viewMatrix[2][0]);
                const FLOAT vy=-(sun.direction[0]*viewMatrix[0][1]+sun.direction[1]*viewMatrix[1][1]+sun.direction[2]*viewMatrix[2][1]);
                const FLOAT vz=-(sun.direction[0]*viewMatrix[0][2]+sun.direction[1]*viewMatrix[1][2]+sun.direction[2]*viewMatrix[2][2]);
                const FLOAT clipX=vx*projectionMatrix[0][0]+vy*projectionMatrix[1][0]+vz*projectionMatrix[2][0];
                const FLOAT clipY=vx*projectionMatrix[0][1]+vy*projectionMatrix[1][1]+vz*projectionMatrix[2][1];
                const FLOAT clipW=vx*projectionMatrix[0][3]+vy*projectionMatrix[1][3]+vz*projectionMatrix[2][3];
                if(clipW>1.0e-6f){
                    const FLOAT ndcX=clipX/clipW,ndcY=clipY/clipW;
                    impl->postFXSettings.godRays1[2]=0.5f+ndcX*0.5f;
                    impl->postFXSettings.godRays1[3]=0.5f-ndcY*0.5f;
                    if(impl->postFXSettings.godRays1[2]>-0.5f && impl->postFXSettings.godRays1[2]<1.5f &&
                       impl->postFXSettings.godRays1[3]>-0.5f && impl->postFXSettings.godRays1[3]<1.5f){
                        impl->postFXSettings.godRays2[2]=1.0f;
                        impl->godRaysSourceCaptured=true;
                    }
                }
            }
        }else{
            impl->postFXSettings.godRays2[2]=1.0f;
            impl->godRaysSourceCaptured=true;
        }
        if(fabsf(projectionMatrix[3][2])>1.0e-8f && fabsf(projectionMatrix[2][2])>1.0e-8f){
            impl->postFXSettings.depthParams[0]=projectionMatrix[3][2];
            impl->postFXSettings.depthParams[1]=projectionMatrix[2][2];
            impl->postFXSettings.ssr2[1]=fabsf(projectionMatrix[0][0]);
            impl->postFXSettings.ssr2[2]=fabsf(projectionMatrix[1][1]);
            memcpy(impl->postFXSettings.ssrView0,viewMatrix[0],sizeof(FLOAT)*3);
            memcpy(impl->postFXSettings.ssrView1,viewMatrix[1],sizeof(FLOAT)*3);
            memcpy(impl->postFXSettings.ssrView2,viewMatrix[2],sizeof(FLOAT)*3);
        }
    }
    gxDX12MatrixMultiply(worldMatrix,viewMatrix,worldView);
    if(impl->shadowPassActive)
        gxDX12MatrixMultiply(worldMatrix,impl->shadowViewProjection[impl->shadowCascadeIndex],worldViewProjection);
    else gxDX12MatrixMultiply(worldView,projectionMatrix,worldViewProjection);

    gxDX12DrawConstants constants;
    memset(&constants,0,sizeof(constants));
    memcpy(constants.worldViewProjection,&worldViewProjection[0][0],sizeof(constants.worldViewProjection));
    memcpy(constants.worldView,&worldView[0][0],sizeof(constants.worldView));
    gxDX12BuildNormalMatrix(worldView,constants.normalMatrix);
    memcpy(constants.materialColor,impl->materialColor,sizeof(constants.materialColor));
    constants.materialParameters[0]=(impl->materialShininess>1.0f)?1.0f:impl->materialShininess;
    constants.materialParameters[1]=(impl->materialShininess>0.0f)?(impl->materialShininess*128.0f):1.0f;
    constants.materialParameters[2]=impl->materialRoughness;
    constants.materialParameters[3]=impl->materialMetallic;
    memcpy(constants.ambient,impl->ambientColor,sizeof(impl->ambientColor));
    constants.ambient[3]=(FLOAT)impl->lightCount;
    memcpy(constants.fogColor,impl->fogColor,sizeof(impl->fogColor));
    constants.fogParameters[0]=(FLOAT)impl->fogMode;
    constants.fogParameters[1]=impl->fogStart;
    constants.fogParameters[2]=impl->fogEnd;
    constants.fogParameters[3]=impl->fogDensity;
    constants.renderOptions[0]=impl->alphaTestEnabled ? 1.0f : 0.0f;
    constants.renderOptions[1]=impl->alphaReference;
    constants.renderOptions[2]=(FLOAT)impl->activeTextureStageCount;
    constants.renderOptions[3]=(FLOAT)impl->activeBlendMode;
    constants.renderFeatures[0]=(FLOAT)impl->activeRenderFeatures;
    for(int stage=0;stage<impl->activeTextureStageCount && stage<8;++stage){
        const gxDX12TextureStage &source=impl->activeTextureStages[stage];
        if(!source.canvas) continue;
        const int canvasFlags=source.canvas->getFlags();
        FLOAT *options=constants.textureStageOptions[stage];
        options[0]=(FLOAT)source.blend;
        options[1]=(FLOAT)impl->getSamplerIndex(canvasFlags);
        int optionFlags=0;
        if(canvasFlags & gxCanvas::CANVAS_TEX_ALPHA) optionFlags|=1;
        if(source.flags & 0x0001) optionFlags|=2;
        if(source.cubeMode & gxCanvas::CUBESPACE_CAMERA) optionFlags|=4;
        if(source.direct12Map){
            optionFlags|=(source.direct12Channel&3)<<5;
            int mapIndex=source.direct12Map-1;
            if(mapIndex>=0 && mapIndex<4){
                FLOAT intensity=source.direct12Intensity;
                if(intensity<1.0f) intensity=1.0f;
                if(intensity>4.0f) intensity=4.0f;
                constants.pbrMapIntensities[mapIndex]=intensity;
            }
        }
        options[2]=(FLOAT)optionFlags;
        if(source.direct12Map){
            options[3]=(FLOAT)(6+source.direct12Map);
        }else if(canvasFlags & gxCanvas::CANVAS_TEX_CUBE){
            const int mode=source.cubeMode & 3;
            options[3]=(FLOAT)(mode==gxCanvas::CUBEMODE_NORMAL ? 3 : (mode==gxCanvas::CUBEMODE_POSITION ? 4 : 2));
        }else if(canvasFlags & gxCanvas::CANVAS_TEX_SPHERE){
            options[3]=5.0f;
        }else{
            options[3]=1.0f;
        }
        FLOAT *matrix=constants.textureMatrices[stage];
        if(source.hasMatrix){
            matrix[0]=source.matrix[0][0]; matrix[1]=source.matrix[0][1];
            matrix[4]=source.matrix[1][0]; matrix[5]=source.matrix[1][1];
            matrix[12]=source.matrix[3][0]; matrix[13]=source.matrix[3][1];
            matrix[10]=1.0f; matrix[15]=1.0f;
        }else{
            matrix[0]=matrix[5]=matrix[10]=matrix[15]=1.0f;
        }
    }

    // A view matrix is rigid in the Blitz3D camera path; transpose its 3x3
    // rotation to obtain the view-to-world direction transform for world cubemaps.
    constants.viewToWorld[0]=viewMatrix[0][0]; constants.viewToWorld[1]=viewMatrix[1][0]; constants.viewToWorld[2]=viewMatrix[2][0];
    constants.viewToWorld[4]=viewMatrix[0][1]; constants.viewToWorld[5]=viewMatrix[1][1]; constants.viewToWorld[6]=viewMatrix[2][1];
    constants.viewToWorld[8]=viewMatrix[0][2]; constants.viewToWorld[9]=viewMatrix[1][2]; constants.viewToWorld[10]=viewMatrix[2][2];
    constants.viewToWorld[12]=-(viewMatrix[3][0]*constants.viewToWorld[0]+viewMatrix[3][1]*constants.viewToWorld[4]+viewMatrix[3][2]*constants.viewToWorld[8]);
    constants.viewToWorld[13]=-(viewMatrix[3][0]*constants.viewToWorld[1]+viewMatrix[3][1]*constants.viewToWorld[5]+viewMatrix[3][2]*constants.viewToWorld[9]);
    constants.viewToWorld[14]=-(viewMatrix[3][0]*constants.viewToWorld[2]+viewMatrix[3][1]*constants.viewToWorld[6]+viewMatrix[3][2]*constants.viewToWorld[10]);
    constants.viewToWorld[15]=1.0f;

    for(UINT light=0;light<impl->lightCount && light<8;++light){
        const gxDX12Light &source=impl->lights[light];
        gxDX12LightConstants &destination=constants.lights[light];
        destination.positionType[3]=(FLOAT)source.type;
        destination.directionRange[3]=source.range;
        memcpy(destination.diffuseColor,source.diffuse,3*sizeof(FLOAT));
        destination.diffuseColor[3]=1.0f;
        memcpy(destination.specularColor,source.specular,3*sizeof(FLOAT));
        destination.attenuation[0]=source.attenuation0;
        destination.attenuation[1]=source.attenuation1;
        destination.attenuation[2]=source.attenuation2;
        destination.attenuation[3]=source.falloff;
        destination.spotCones[0]=source.innerConeCos;
        destination.spotCones[1]=source.outerConeCos;
        FLOAT x=source.direction[0],y=source.direction[1],z=source.direction[2];
        destination.directionRange[0]=x*viewMatrix[0][0]+y*viewMatrix[1][0]+z*viewMatrix[2][0];
        destination.directionRange[1]=x*viewMatrix[0][1]+y*viewMatrix[1][1]+z*viewMatrix[2][1];
        destination.directionRange[2]=x*viewMatrix[0][2]+y*viewMatrix[1][2]+z*viewMatrix[2][2];
        const FLOAT directionLength=sqrtf(destination.directionRange[0]*destination.directionRange[0]+destination.directionRange[1]*destination.directionRange[1]+destination.directionRange[2]*destination.directionRange[2]);
        if(directionLength>1.0e-8f){
            destination.directionRange[0]/=directionLength;
            destination.directionRange[1]/=directionLength;
            destination.directionRange[2]/=directionLength;
        }
        const FLOAT px=source.position[0],py=source.position[1],pz=source.position[2];
        destination.positionType[0]=px*viewMatrix[0][0]+py*viewMatrix[1][0]+pz*viewMatrix[2][0]+viewMatrix[3][0];
        destination.positionType[1]=px*viewMatrix[0][1]+py*viewMatrix[1][1]+pz*viewMatrix[2][1]+viewMatrix[3][1];
        destination.positionType[2]=px*viewMatrix[0][2]+py*viewMatrix[1][2]+pz*viewMatrix[2][2]+viewMatrix[3][2];
    }
    memcpy(constants.shadowViewProjection,impl->shadowViewProjection,sizeof(constants.shadowViewProjection));
    memcpy(constants.shadowCascadeSplits,impl->shadowCascadeSplits,sizeof(constants.shadowCascadeSplits));
    constants.shadowParameters[0]=impl->shadowEnabled ? impl->shadowStrength : 0.0f;
    constants.shadowParameters[1]=impl->shadowBias;
    constants.shadowParameters[2]=impl->shadowPCFRadius;
    constants.shadowParameters[3]=1.0f/(FLOAT)impl->shadowResolution;

    D3D12_GPU_VIRTUAL_ADDRESS constantsAddress=0;
    if(!impl->uploadDrawConstants(constants,&constantsAddress)) return false;
    impl->ensureGraphicsBindings();
    impl->bindTextureTables(textureDescriptors2D,textureDescriptorsCube);
    int blendIndex=impl->activeBlendMode;
    int depthIndex=impl->activeDepthMode;
    if(blendIndex<0 || blendIndex>3) blendIndex=(blendIndex==0)?0:1;
    if(depthIndex<0 || depthIndex>2) depthIndex=0;
    const int twoSided=(impl->activeRenderFeatures & 0x0010) ? 1 : 0;
    const int wireframe=(impl->activeRenderFeatures & 0x0040) ? 1 : 0;
    const int flipped=(impl->activeRenderFeatures & GX_DX12_RENDER_FEATURE_FLIPPED_TRIS) ? 1 : 0;
    ID3D12PipelineState *drawPipeline=impl->shadowPassActive ? impl->shadowPipelineState.Get() : (impl->activeRenderTargetId ?
        impl->enginePipelineStates[blendIndex][depthIndex][twoSided][wireframe][flipped].Get() :
        ((impl->overlayActive || !impl->ssrMaterialWriteActive) ?
            impl->engineHDRSinglePipelineStates[blendIndex][depthIndex][twoSided][wireframe][flipped].Get() :
            impl->engineHDRPipelineStates[blendIndex][depthIndex][twoSided][wireframe][flipped].Get()));
    if(!drawPipeline){
        impl->lastError="The selected DX12 engine blend/depth pipeline state is unavailable.";
        return false;
    }
    impl->bindPipeline(drawPipeline);
    impl->commandList->SetGraphicsRootConstantBufferView(0,constantsAddress);
    impl->commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    impl->commandList->IASetVertexBuffers(0,1,&buffers->vertexView);
    impl->commandList->IASetIndexBuffer(&buffers->indexView);
    impl->commandList->DrawIndexedInstanced((UINT)(triangleCount*3),1,(UINT)(firstTriangle*3),firstVertex,0);
    if(profileMesh){
        LARGE_INTEGER profilerMeshEnd;
        QueryPerformanceCounter(&profilerMeshEnd);
        gxDX12ProfilerFrameStats &stats=impl->profilerFrameStats[impl->frameIndex];
        stats.meshDrawCpuMs+=impl->profilerElapsedMs(profilerMeshStart,profilerMeshEnd);
        ++stats.meshDrawCalls;
        stats.triangles+=(UINT64)triangleCount;
    }
    impl->lastError.clear();
    return true;
}

static FLOAT gxDX12Dot3(const FLOAT a[3],const FLOAT b[3]){
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
static void gxDX12Cross3(const FLOAT a[3],const FLOAT b[3],FLOAT output[3]){
    output[0]=a[1]*b[2]-a[2]*b[1];
    output[1]=a[2]*b[0]-a[0]*b[2];
    output[2]=a[0]*b[1]-a[1]*b[0];
}
static FLOAT gxDX12Normalize3(FLOAT value[3]){
    const FLOAT length=sqrtf(gxDX12Dot3(value,value));
    if(length>1.0e-8f){ value[0]/=length; value[1]/=length; value[2]/=length; }
    return length;
}

bool gxRendererDX12::flushScene(){
    if(!impl || !impl->frameOpen || impl->deviceLost) return false;
    if(impl->queuedSceneDraws.empty()) return true;

    gxDX12QueuedDraw &camera=impl->queuedSceneDraws[0];
    int primaryLight=-1;
    FLOAT brightest=0.0f;
    for(UINT i=0;i<camera.lightCount && i<8;++i){
        const gxDX12Light &light=camera.lights[i];
        if(light.type!=0) continue;
        const FLOAT lum=0.2126f*light.diffuse[0]+0.7152f*light.diffuse[1]+0.0722f*light.diffuse[2];
        if(lum>brightest){ brightest=lum; primaryLight=(int)i; }
    }
    bool useShadows=impl->shadowEnabled && impl->shadowStrength>0.0001f &&
        impl->shadowMap && impl->shadowPipelineState && primaryLight>=0;
    if(useShadows){
        FLOAT viewProjection[4][4],inverseViewProjection[4][4];
        gxDX12MatrixMultiply(camera.view,camera.projection,viewProjection);
        if(!gxDX12InvertMatrix(viewProjection,inverseViewProjection)) useShadows=false;
        FLOAT nearCorners[4][3],farCorners[4][3];
        FLOAT nearDepth=0.0f,farDepth=0.0f;
        if(useShadows){
            for(int corner=0;corner<4;++corner){
                const FLOAT x=(corner&1)?1.0f:-1.0f;
                const FLOAT y=(corner&2)?1.0f:-1.0f;
                for(int plane=0;plane<2;++plane){
                    const FLOAT z=plane?1.0f:0.0f;
                    FLOAT worldH[4];
                    for(int column=0;column<4;++column)
                        worldH[column]=x*inverseViewProjection[0][column]+y*inverseViewProjection[1][column]+
                            z*inverseViewProjection[2][column]+inverseViewProjection[3][column];
                    if(fabsf(worldH[3])<1.0e-8f){ useShadows=false; break; }
                    const FLOAT inverseW=1.0f/worldH[3];
                    FLOAT worldPoint[3]={worldH[0]*inverseW,worldH[1]*inverseW,worldH[2]*inverseW};
                    FLOAT cameraPoint[4]={0,0,0,0};
                    for(int column=0;column<4;++column)
                        cameraPoint[column]=worldPoint[0]*camera.view[0][column]+worldPoint[1]*camera.view[1][column]+
                            worldPoint[2]*camera.view[2][column]+camera.view[3][column];
                    FLOAT *destination=plane?farCorners[corner]:nearCorners[corner];
                    destination[0]=worldPoint[0]; destination[1]=worldPoint[1]; destination[2]=worldPoint[2];
                    if(plane) farDepth+=fabsf(cameraPoint[2])*0.25f;
                    else nearDepth+=fabsf(cameraPoint[2])*0.25f;
                }
                if(!useShadows) break;
            }
            if(farDepth<=nearDepth+0.01f) useShadows=false;
        }
        FLOAT splits[4]={0,0,0,(FLOAT)primaryLight};
        if(useShadows){
            const FLOAT nearDistance=(nearDepth>0.001f)?nearDepth:0.1f;
            const FLOAT farDistance=(impl->shadowDistance>nearDistance)?fminf(farDepth,impl->shadowDistance):farDepth;
            if(farDistance<=nearDistance+0.01f) useShadows=false;
            else{
                for(int cascade=0;cascade<3;++cascade){
                    const FLOAT ratio=(FLOAT)(cascade+1)/3.0f;
                    const FLOAT uniformSplit=nearDistance+(farDistance-nearDistance)*ratio;
                    const FLOAT logarithmicSplit=nearDistance*powf(farDistance/nearDistance,ratio);
                    splits[cascade]=impl->shadowCascadeLambda*logarithmicSplit+
                        (1.0f-impl->shadowCascadeLambda)*uniformSplit;
                }
                splits[2]=farDistance;
                impl->shadowCascadeSplits[0]=splits[0];
                impl->shadowCascadeSplits[1]=splits[1];
                impl->shadowCascadeSplits[2]=splits[2];
                impl->shadowCascadeSplits[3]=splits[3];
                const gxDX12Light &sun=camera.lights[primaryLight];
                FLOAT forward[3]={sun.direction[0],sun.direction[1],sun.direction[2]};
                if(gxDX12Normalize3(forward)<1.0e-8f) useShadows=false;
                for(int cascade=0;useShadows && cascade<3;++cascade){
                    const FLOAT sliceNear=(cascade==0)?nearDistance:splits[cascade-1];
                    const FLOAT sliceFar=splits[cascade];
                    FLOAT corners[8][3],center[3]={0,0,0};
                    int cornerIndex=0;
                    for(int plane=0;plane<2;++plane){
                        const FLOAT depth=plane?sliceFar:sliceNear;
                        const FLOAT t=(depth-nearDepth)/(farDepth-nearDepth);
                        for(int corner=0;corner<4;++corner){
                            for(int axis=0;axis<3;++axis)
                                corners[cornerIndex][axis]=nearCorners[corner][axis]+(farCorners[corner][axis]-nearCorners[corner][axis])*t;
                            for(int axis=0;axis<3;++axis) center[axis]+=corners[cornerIndex][axis]/8.0f;
                            ++cornerIndex;
                        }
                    }
                    FLOAT radius=0.0f;
                    for(int corner=0;corner<8;++corner){
                        FLOAT delta[3]={corners[corner][0]-center[0],corners[corner][1]-center[1],corners[corner][2]-center[2]};
                        radius=fmaxf(radius,sqrtf(gxDX12Dot3(delta,delta)));
                    }
                    radius=fmaxf(radius,1.0f)*1.05f;
                    FLOAT up[3]={0.0f,1.0f,0.0f};
                    if(fabsf(gxDX12Dot3(up,forward))>0.94f){ up[0]=0.0f; up[1]=0.0f; up[2]=1.0f; }
                    FLOAT right[3],lightUp[3];
                    gxDX12Cross3(up,forward,right);
                    if(gxDX12Normalize3(right)<1.0e-8f){ useShadows=false; break; }
                    gxDX12Cross3(forward,right,lightUp);
                    gxDX12Normalize3(lightUp);
                    const FLOAT texel=(2.0f*radius)/(FLOAT)impl->shadowResolution;
                    const FLOAT projectedRight=gxDX12Dot3(center,right);
                    const FLOAT projectedUp=gxDX12Dot3(center,lightUp);
                    const FLOAT snapRight=floorf(projectedRight/texel+0.5f)*texel;
                    const FLOAT snapUp=floorf(projectedUp/texel+0.5f)*texel;
                    for(int axis=0;axis<3;++axis)
                        center[axis]+=right[axis]*(snapRight-projectedRight)+lightUp[axis]*(snapUp-projectedUp);
                    FLOAT eye[3]={center[0]-forward[0]*(radius+10.0f),center[1]-forward[1]*(radius+10.0f),center[2]-forward[2]*(radius+10.0f)};
                    FLOAT lightView[4][4];
                    gxDX12MatrixIdentity(lightView);
                    for(int axis=0;axis<3;++axis){
                        lightView[axis][0]=right[axis];
                        lightView[axis][1]=lightUp[axis];
                        lightView[axis][2]=forward[axis];
                    }
                    lightView[3][0]=-gxDX12Dot3(eye,right);
                    lightView[3][1]=-gxDX12Dot3(eye,lightUp);
                    lightView[3][2]=-gxDX12Dot3(eye,forward);
                    FLOAT lightProjection[4][4];
                    memset(lightProjection,0,sizeof(lightProjection));
                    const FLOAT lightNear=0.1f,lightFar=2.0f*(radius+10.0f)+0.1f;
                    lightProjection[0][0]=1.0f/radius;
                    lightProjection[1][1]=1.0f/radius;
                    lightProjection[2][2]=1.0f/(lightFar-lightNear);
                    lightProjection[3][2]=-lightNear/(lightFar-lightNear);
                    lightProjection[3][3]=1.0f;
                    gxDX12MatrixMultiply(lightView,lightProjection,impl->shadowViewProjection[cascade]);
                }
            }
        }
    }
    if(!useShadows){
        impl->shadowCascadeSplits[0]=impl->shadowCascadeSplits[1]=impl->shadowCascadeSplits[2]=0.0f;
        impl->shadowCascadeSplits[3]=-1.0f;
    }

    if(useShadows){
        D3D12_RESOURCE_BARRIER barrier;
        memset(&barrier,0,sizeof(barrier));
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource=impl->shadowMap.Get();
        barrier.Transition.StateBefore=impl->shadowMapState;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        impl->recordResourceBarrier(1,&barrier);
        impl->shadowMapState=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        impl->shadowPassActive=true;
        impl->ensureGraphicsBindings();
        D3D12_VIEWPORT shadowViewport;
        shadowViewport.TopLeftX=0.0f; shadowViewport.TopLeftY=0.0f;
        shadowViewport.Width=(FLOAT)impl->shadowResolution; shadowViewport.Height=(FLOAT)impl->shadowResolution;
        shadowViewport.MinDepth=0.0f; shadowViewport.MaxDepth=1.0f;
        D3D12_RECT shadowScissor={0,0,(LONG)impl->shadowResolution,(LONG)impl->shadowResolution};
        bool shadowPassSuccess=true;
        for(UINT cascade=0;cascade<3 && shadowPassSuccess;++cascade){
            impl->shadowCascadeIndex=cascade;
            D3D12_CPU_DESCRIPTOR_HANDLE dsv=impl->dsvHeap->GetCPUDescriptorHandleForHeapStart();
            dsv.ptr+=(SIZE_T)(cascade+1u)*(SIZE_T)impl->dsvDescriptorSize;
            impl->commandList->OMSetRenderTargets(0,0,FALSE,&dsv);
            impl->commandList->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1.0f,0,0,0);
            impl->commandList->RSSetViewports(1,&shadowViewport);
            impl->commandList->RSSetScissorRects(1,&shadowScissor);
            for(size_t drawIndex=0;drawIndex<impl->queuedSceneDraws.size();++drawIndex){
                const gxDX12QueuedDraw &draw=impl->queuedSceneDraws[drawIndex];
                if(!draw.mesh || draw.blendMode!=0 || draw.depthMode==1) continue;
                impl->ambientColor[0]=draw.ambient[0]; impl->ambientColor[1]=draw.ambient[1]; impl->ambientColor[2]=draw.ambient[2];
                memcpy(impl->materialColor,draw.material,sizeof(impl->materialColor));
                impl->materialShininess=draw.shininess; impl->materialRoughness=draw.roughness; impl->materialMetallic=draw.metallic;
                impl->lightCount=draw.lightCount; memcpy(impl->lights,draw.lights,sizeof(impl->lights));
                memcpy(impl->fogColor,draw.fogColor,sizeof(impl->fogColor));
                impl->fogStart=draw.fogStart; impl->fogEnd=draw.fogEnd; impl->fogDensity=draw.fogDensity; impl->fogMode=draw.fogMode;
                impl->activeTextureStageCount=draw.textureStageCount; memcpy(impl->activeTextureStages,draw.textureStages,sizeof(impl->activeTextureStages));
                impl->activeRenderFeatures=draw.renderFeatures; impl->activeBlendMode=draw.blendMode; impl->activeDepthMode=draw.depthMode;
                impl->alphaTestEnabled=draw.alphaTest; impl->alphaReference=draw.alphaReference;
                if(!drawMeshImmediate(*draw.mesh,draw.firstVertex,draw.vertexCount,draw.firstTriangle,draw.triangleCount,
                    &draw.world[0][0],&draw.view[0][0],&draw.projection[0][0])){
                    shadowPassSuccess=false;
                    break;
                }
            }
        }
        impl->shadowPassActive=false;
        memset(&barrier,0,sizeof(barrier));
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource=impl->shadowMap.Get();
        barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        impl->recordResourceBarrier(1,&barrier);
        impl->shadowMapState=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        D3D12_CPU_DESCRIPTOR_HANDLE color=impl->currentRTV();
        D3D12_CPU_DESCRIPTOR_HANDLE depth=impl->currentDSV();
        if(!impl->activeRenderTargetId && impl->ssrMaterialWriteActive){
            D3D12_CPU_DESCRIPTOR_HANDLE targets[2]={color,impl->currentMaterialRTV()};
            impl->commandList->OMSetRenderTargets(2,targets,FALSE,&depth);
        }else impl->commandList->OMSetRenderTargets(1,&color,FALSE,&depth);
        impl->resetGraphicsStateCache();
        if(!shadowPassSuccess){ impl->queuedSceneDraws.clear(); return false; }
    }

    bool success=true;
    for(size_t drawIndex=0;drawIndex<impl->queuedSceneDraws.size();++drawIndex){
        const gxDX12QueuedDraw &draw=impl->queuedSceneDraws[drawIndex];
        if(!draw.mesh) continue;
        impl->ambientColor[0]=draw.ambient[0]; impl->ambientColor[1]=draw.ambient[1]; impl->ambientColor[2]=draw.ambient[2];
        memcpy(impl->materialColor,draw.material,sizeof(impl->materialColor));
        impl->materialShininess=draw.shininess; impl->materialRoughness=draw.roughness; impl->materialMetallic=draw.metallic;
        impl->lightCount=draw.lightCount; memcpy(impl->lights,draw.lights,sizeof(impl->lights));
        memcpy(impl->fogColor,draw.fogColor,sizeof(impl->fogColor));
        impl->fogStart=draw.fogStart; impl->fogEnd=draw.fogEnd; impl->fogDensity=draw.fogDensity; impl->fogMode=draw.fogMode;
        impl->activeTextureStageCount=draw.textureStageCount; memcpy(impl->activeTextureStages,draw.textureStages,sizeof(impl->activeTextureStages));
        impl->activeRenderFeatures=draw.renderFeatures; impl->activeBlendMode=draw.blendMode; impl->activeDepthMode=draw.depthMode;
        impl->alphaTestEnabled=draw.alphaTest; impl->alphaReference=draw.alphaReference;
        impl->activeViewport=draw.viewport; impl->activeScissor=draw.scissor;
        impl->commandList->RSSetViewports(1,&draw.viewport);
        impl->commandList->RSSetScissorRects(1,&draw.scissor);
        if(!drawMeshImmediate(*draw.mesh,draw.firstVertex,draw.vertexCount,draw.firstTriangle,draw.triangleCount,
            &draw.world[0][0],&draw.view[0][0],&draw.projection[0][0])){ success=false; break; }
    }
    impl->queuedSceneDraws.clear();
    return success;
}

bool gxRendererDX12::draw2D(const gxDX12Vertex2D *vertices,int vertexCount,gxCanvas *texture,
                              int logicalWidth,int logicalHeight,
                              int clipLeft,int clipTop,int clipRight,int clipBottom,
                              unsigned int maskColor,bool useColorKey,bool alphaBlend,
                              bool modulateTextureWithVertexColor){
    if(!impl || !impl->initialized || impl->deviceLost || !vertices || vertexCount<3 || vertexCount%3!=0){
        if(impl) impl->lastError="DX12 2D drawing requires a valid triangle list and initialized renderer.";
        return false;
    }
    LARGE_INTEGER profiler2DStart;
    const bool profile2D=impl->profilerAvailable;
    if(profile2D) QueryPerformanceCounter(&profiler2DStart);
    if(logicalWidth<=0 || logicalHeight<=0){
        impl->lastError="DX12 2D drawing received invalid logical canvas dimensions.";
        return false;
    }
    if(vertexCount>(int)(UINT_MAX/sizeof(gxDX12MeshVertex))){
        impl->lastError="The DX12 2D vertex upload exceeds the supported buffer size.";
        return false;
    }
    if(impl->frameSubmitted){
        impl->lastError="DX12 2D drawing cannot append to a frame that has already been submitted.";
        return false;
    }
    if(!impl->queuedSceneDraws.empty() && !flushScene()) return false;
    if(!impl->frameOpen && !beginFrame()) return false;
    if(!impl->activeRenderTargetId){
        if(!impl->postFXInclude2D){
            if(!impl->activateOverlayTarget()){
                impl->lastError="The DX12 2D overlay target could not be activated.";
                return false;
            }
        }else if(impl->overlayActive){
            // PostFX_Include2D may change during an open frame. When switching
            // back to true, subsequent 2D draws rejoin the HDR scene target.
            if(!impl->activateSceneAfterOverlay()) return false;
        }
    }

    const FLOAT scaleX=(FLOAT)impl->currentWidth()/(FLOAT)logicalWidth;
    const FLOAT scaleY=(FLOAT)impl->currentHeight()/(FLOAT)logicalHeight;
    const int left=(int)floorf((FLOAT)((clipLeft<0)?0:clipLeft)*scaleX);
    const int top=(int)floorf((FLOAT)((clipTop<0)?0:clipTop)*scaleY);
    const int right=(int)ceilf((FLOAT)((clipRight>logicalWidth)?logicalWidth:clipRight)*scaleX);
    const int bottom=(int)ceilf((FLOAT)((clipBottom>logicalHeight)?logicalHeight:clipBottom)*scaleY);
    if(right<=left || bottom<=top) return true;

    UINT texture2D[8],textureCube[8];
    for(int stage=0;stage<8;++stage){ texture2D[stage]=0; textureCube[stage]=1; }
    if(texture && !impl->ensureTexture(texture,&texture2D[0],&textureCube[0],true)) return false;

    const UINT64 vertexBytes=(UINT64)vertexCount*(UINT64)sizeof(gxDX12MeshVertex);
    if(vertexBytes==0 || vertexBytes>UINT_MAX){
        impl->lastError="The DX12 2D vertex upload size is invalid.";
        return false;
    }
    void *mapped=0;
    D3D12_GPU_VIRTUAL_ADDRESS vertexGpuAddress=0;
    if(!impl->allocateFrameUpload(vertexBytes,16,&mapped,&vertexGpuAddress)) return false;
    gxDX12MeshVertex *destination=(gxDX12MeshVertex*)mapped;
    for(int i=0;i<vertexCount;++i){
        destination[i].position[0]=vertices[i].x;
        destination[i].position[1]=vertices[i].y;
        destination[i].position[2]=0.5f;
        const unsigned int color=vertices[i].color;
        destination[i].color[0]=(FLOAT)((color>>16)&255)/255.0f;
        destination[i].color[1]=(FLOAT)((color>>8)&255)/255.0f;
        destination[i].color[2]=(FLOAT)(color&255)/255.0f;
        destination[i].color[3]=(FLOAT)((color>>24)&255)/255.0f;
        destination[i].normal[0]=0.0f;
        destination[i].normal[1]=0.0f;
        destination[i].normal[2]=1.0f;
        destination[i].texcoord0[0]=vertices[i].u;
        destination[i].texcoord0[1]=vertices[i].v;
        destination[i].texcoord1[0]=vertices[i].u;
        destination[i].texcoord1[1]=vertices[i].v;
    }
    D3D12_VERTEX_BUFFER_VIEW vertexView;
    vertexView.BufferLocation=vertexGpuAddress;
    vertexView.SizeInBytes=(UINT)vertexBytes;
    vertexView.StrideInBytes=sizeof(gxDX12MeshVertex);

    gxDX12DrawConstants constants;
    memset(&constants,0,sizeof(constants));
    // Row-vector orthographic transform from pixel coordinates to D3D NDC.
    constants.worldViewProjection[0]=2.0f/(FLOAT)logicalWidth;
    constants.worldViewProjection[5]=-2.0f/(FLOAT)logicalHeight;
    constants.worldViewProjection[10]=1.0f;
    constants.worldViewProjection[12]=-1.0f;
    constants.worldViewProjection[13]=1.0f;
    constants.worldViewProjection[15]=1.0f;
    constants.worldView[0]=constants.worldView[5]=constants.worldView[10]=constants.worldView[15]=1.0f;
    constants.normalMatrix[0]=constants.normalMatrix[5]=constants.normalMatrix[10]=1.0f;
    constants.materialColor[0]=constants.materialColor[1]=constants.materialColor[2]=constants.materialColor[3]=1.0f;
    constants.materialParameters[2]=1.0f;
    constants.materialParameters[3]=0.0f;
    constants.ambient[0]=constants.ambient[1]=constants.ambient[2]=1.0f;
    constants.renderOptions[0]=0.0f;
    constants.renderOptions[1]=0.0f;
    constants.renderOptions[2]=texture ? 1.0f : 0.0f;
    constants.renderOptions[3]=alphaBlend ? 1.0f : 0.0f;
    // Fullbright + vertex color/alpha + no fog: 2D must not inherit 3D lights.
    constants.renderFeatures[0]=(FLOAT)(0x0001|0x0002|0x0008|0x0020);
    if(texture){
        const int flags=texture->getFlags();
        FLOAT *options=constants.textureStageOptions[0];
        options[0]=0.0f; // replace with source texel
        // Legacy DirectDraw 2D blits use point sampling; keep this separate
        // from the sampler policy used by 3D material textures.
        options[1]=(FLOAT)impl->getSamplerIndex(flags|gxCanvas::CANVAS_TEX_POINT);
        int optionFlags=1; // retain the source alpha channel
        if(useColorKey) optionFlags|=8;
        if(modulateTextureWithVertexColor) optionFlags|=16;
        options[2]=(FLOAT)optionFlags;
        options[3]=1.0f; // ordinary 2D UVs
        constants.textureMatrices[0][0]=1.0f;
        constants.textureMatrices[0][5]=1.0f;
        constants.textureMatrices[0][10]=1.0f;
        constants.textureMatrices[0][15]=1.0f;
        if(useColorKey){
            constants.textureOptions[0]=1.0f;
            constants.textureOptions[1]=(FLOAT)((maskColor>>16)&255)/255.0f;
            constants.textureOptions[2]=(FLOAT)((maskColor>>8)&255)/255.0f;
            constants.textureOptions[3]=(FLOAT)(maskColor&255)/255.0f;
        }
    }

    D3D12_GPU_VIRTUAL_ADDRESS constantsAddress=0;
    if(!impl->uploadDrawConstants(constants,&constantsAddress)) return false;

    D3D12_VIEWPORT viewport;
    viewport.TopLeftX=0.0f; viewport.TopLeftY=0.0f;
    viewport.Width=(FLOAT)impl->currentWidth(); viewport.Height=(FLOAT)impl->currentHeight();
    viewport.MinDepth=0.0f; viewport.MaxDepth=1.0f;
    impl->activeViewport=viewport;
    impl->commandList->RSSetViewports(1,&viewport);
    D3D12_RECT scissor;
    scissor.left=left; scissor.top=top; scissor.right=right; scissor.bottom=bottom;
    impl->activeScissor=scissor;
    impl->commandList->RSSetScissorRects(1,&scissor);

    impl->ensureGraphicsBindings();
    impl->bindTextureTables(texture2D,textureCube);
    const int blendIndex=alphaBlend ? 1 : 0;
    ID3D12PipelineState *pipeline=impl->activeRenderTargetId ?
        impl->enginePipelineStates[blendIndex][1][1][0][0].Get() :
        ((impl->overlayActive || !impl->ssrMaterialWriteActive) ?
            impl->engineHDRSinglePipelineStates[blendIndex][1][1][0][0].Get() :
            impl->engineHDRPipelineStates[blendIndex][1][1][0][0].Get());
    if(!pipeline){
        impl->lastError="The DX12 2D blend/depth pipeline state is unavailable.";
        return false;
    }
    impl->bindPipeline(pipeline);
    impl->commandList->SetGraphicsRootConstantBufferView(0,constantsAddress);
    impl->commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    impl->commandList->IASetVertexBuffers(0,1,&vertexView);
    impl->commandList->DrawInstanced((UINT)vertexCount,1,0,0);
    if(profile2D){
        LARGE_INTEGER profiler2DEnd;
        QueryPerformanceCounter(&profiler2DEnd);
        gxDX12ProfilerFrameStats &stats=impl->profilerFrameStats[impl->frameIndex];
        stats.draw2DCpuMs+=impl->profilerElapsedMs(profiler2DStart,profiler2DEnd);
        ++stats.draw2DDrawCalls;
        stats.vertices2D+=(UINT64)vertexCount;
    }

    // Both allocations live in the persistently-mapped frame upload arena.
    // The arena cursor is reset only after this frame slot's fence completes.
    impl->lastError.clear();
    return true;
}


bool gxRendererDX12::hasRenderTarget(const gxCanvas *canvas) const{
    if(!impl || !canvas) return false;
    std::map<unsigned long long,gxDX12CanvasRenderTarget>::const_iterator found=
        impl->canvasRenderTargets.find(canvas->getUniqueId());
    return found!=impl->canvasRenderTargets.end() && !found->second.pendingRelease;
}

bool gxRendererDX12::isActiveRenderTarget(const gxCanvas *canvas) const{
    return impl && canvas && impl->activeRenderTargetId==canvas->getUniqueId();
}

void gxRendererDX12::releaseRenderTarget(gxCanvas *canvas){
    if(!impl || !canvas) return;
    const unsigned long long id=canvas->getUniqueId();
    std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator found=impl->canvasRenderTargets.find(id);
    if(found==impl->canvasRenderTargets.end()) return;
    if(impl->activeRenderTargetId==id && impl->frameOpen) endRenderTarget();
    found=impl->canvasRenderTargets.find(id);
    if(found!=impl->canvasRenderTargets.end()) found->second.pendingRelease=true;
    if(!impl->frameOpen && !impl->frameSubmitted) impl->purgePendingRenderTargets();
}

void gxRendererDX12::releaseMesh(const gxMesh *mesh){
    if(!impl || !mesh) return;
    // Resource destruction is deferred until each frame slot has passed its
    // fence. This remains safe even when FreeEntity occurs mid-frame.
    impl->pendingMeshReleaseIds.insert(mesh->getUniqueId());
}

bool gxRendererDX12::selectRenderTarget(gxCanvas *canvas){
    if(!impl || !impl->initialized || impl->deviceLost) return false;
    if(!impl->queuedSceneDraws.empty() && !flushScene()) return false;
    if(!canvas){
        // Restoring the display buffer must leave a detached 2D overlay and
        // rebind the HDR scene target. The next 2D draw may activate the
        // overlay again when PostFX_Include2D is false.
        if(!impl->frameOpen) return true;
        if(!endRenderTarget()) return false;
        return impl->overlayActive ? impl->activateSceneAfterOverlay() : true;
    }
    // SetBuffer(TextureBuffer(...)) can be followed by 2D drawing without a
    // preceding RenderWorld. Open the command list here so that those draws
    // still target the native DX12 texture rather than its DirectDraw mirror.
    if(!impl->frameOpen && !beginFrame()) return false;
    return beginRenderTarget(canvas);
}

bool gxRendererDX12::beginRenderTarget(gxCanvas *canvas){
    if(!impl || !impl->initialized || impl->deviceLost || !canvas){
        if(impl) impl->lastError="Beginning a DX12 camera render target requires a valid canvas.";
        return false;
    }
    if(impl->frameSubmitted){ impl->lastError="A DX12 camera render target cannot be selected after frame submission."; return false; }
    if(!impl->queuedSceneDraws.empty() && !flushScene()) return false;
    if(!impl->frameOpen && !beginFrame()) return false;
    // A texture-buffer switch from an active 2D overlay must first restore
    // the display HDR target; offscreen rendering never targets the HUD layer.
    if(!impl->activeRenderTargetId && impl->overlayActive && !impl->activateSceneAfterOverlay()) return false;
    const unsigned long long id=canvas->getUniqueId();
    if(impl->activeRenderTargetId==id) return true;
    if(impl->activeRenderTargetId && !endRenderTarget()) return false;

    std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator found=impl->canvasRenderTargets.find(id);
    if(found==impl->canvasRenderTargets.end()){
        gxDX12CanvasRenderTarget created;
        if(!impl->createCanvasRenderTarget(canvas,created)) return false;
        found=impl->canvasRenderTargets.insert(std::make_pair(id,created)).first;
    }
    gxDX12CanvasRenderTarget &target=found->second;
    if(target.pendingRelease){ impl->lastError="The requested DX12 camera render target is pending release."; return false; }
    if(target.width!=(UINT)canvas->getWidth() || target.height!=(UINT)canvas->getHeight()){
        impl->lastError="The requested DX12 camera render target dimensions changed after allocation.";
        return false;
    }
    if(target.canvasModification!=canvas->getModify() &&
       !impl->uploadCanvasToRenderTarget(canvas,target,0,0)) return false;
    if(target.colorState!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE){
        impl->lastError="The DX12 camera render target is not shader-readable before rendering.";
        return false;
    }

    impl->savedDisplayViewport=impl->activeViewport;
    impl->savedDisplayScissor=impl->activeScissor;
    D3D12_RESOURCE_BARRIER barrier;
    memset(&barrier,0,sizeof(barrier));
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=target.color.Get();
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    impl->recordResourceBarrier(1,&barrier);
    target.colorState=D3D12_RESOURCE_STATE_RENDER_TARGET;
    impl->activeRenderTargetId=id;
    impl->activeRenderTargetCanvas=canvas;
    impl->activeRenderWidth=target.width;
    impl->activeRenderHeight=target.height;

    D3D12_CPU_DESCRIPTOR_HANDLE rtv=impl->currentRTV();
    D3D12_CPU_DESCRIPTOR_HANDLE dsv=impl->currentDSV();
    impl->commandList->OMSetRenderTargets(1,&rtv,FALSE,&dsv);
    D3D12_VIEWPORT viewport;
    viewport.TopLeftX=0.0f; viewport.TopLeftY=0.0f;
    viewport.Width=(FLOAT)target.width; viewport.Height=(FLOAT)target.height;
    viewport.MinDepth=0.0f; viewport.MaxDepth=1.0f;
    impl->activeViewport=viewport;
    impl->commandList->RSSetViewports(1,&viewport);
    D3D12_RECT scissor;
    scissor.left=0; scissor.top=0;
    scissor.right=(LONG)target.width; scissor.bottom=(LONG)target.height;
    impl->activeScissor=scissor;
    impl->commandList->RSSetScissorRects(1,&scissor);
    if(!target.depthInitialized){
        impl->commandList->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1.0f,0,0,0);
        target.depthInitialized=true;
    }
    impl->lastError.clear();
    return true;
}

bool gxRendererDX12::endRenderTarget(){
    if(!impl || !impl->initialized || !impl->frameOpen) return false;
    if(!impl->queuedSceneDraws.empty() && !flushScene()) return false;
    if(!impl->activeRenderTargetId) return true;
    std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator found=
        impl->canvasRenderTargets.find(impl->activeRenderTargetId);
    if(found==impl->canvasRenderTargets.end()){
        impl->lastError="The active DX12 render-target resource disappeared before it could be restored.";
        impl->activeRenderTargetId=0;
        impl->activeRenderTargetCanvas=0;
        impl->activeRenderWidth=impl->width;
        impl->activeRenderHeight=impl->height;
        return false;
    }
    gxDX12CanvasRenderTarget &target=found->second;
    D3D12_RESOURCE_BARRIER barrier;
    memset(&barrier,0,sizeof(barrier));
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=target.color.Get();
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    impl->recordResourceBarrier(1,&barrier);
    target.colorState=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if(impl->activeRenderTargetCanvas)
        target.canvasModification=impl->activeRenderTargetCanvas->getModify();

    impl->activeRenderTargetId=0;
    impl->activeRenderTargetCanvas=0;
    impl->activeRenderWidth=impl->width;
    impl->activeRenderHeight=impl->height;
    impl->bindDisplayRenderTargets(false);
    impl->activeViewport=impl->savedDisplayViewport;
    impl->activeScissor=impl->savedDisplayScissor;
    impl->commandList->RSSetViewports(1,&impl->activeViewport);
    impl->commandList->RSSetScissorRects(1,&impl->activeScissor);
    impl->lastError.clear();
    return true;
}

bool gxRendererDX12::readbackRenderTarget(gxCanvas *canvas,unsigned char *rgba,int destinationPitch){
    if(!impl || !impl->initialized || impl->deviceLost || !canvas || !rgba){
        if(impl) impl->lastError="DX12 render-target readback received an invalid canvas, buffer or renderer state.";
        return false;
    }
    std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator found=
        impl->canvasRenderTargets.find(canvas->getUniqueId());
    if(found==impl->canvasRenderTargets.end() || found->second.pendingRelease){
        impl->lastError="The requested canvas has no active native DX12 render target.";
        return false;
    }
    gxDX12CanvasRenderTarget &target=found->second;
    if(target.width>UINT_MAX/4u || destinationPitch<(int)(target.width*4u)){
        impl->lastError="The DX12 render-target readback pitch is invalid.";
        return false;
    }
    gxCanvas *resumeTarget=impl->activeRenderTargetCanvas;
    if(impl->activeRenderTargetId && !endRenderTarget()) return false;
    if(impl->frameSubmitted){ impl->lastError="DX12 render-target readback cannot run after frame submission."; return false; }
    if(!impl->frameOpen && !beginFrame()) return false;
    if(target.colorState!=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE){
        impl->lastError="The DX12 render target is not shader-readable before CPU readback.";
        return false;
    }

    const D3D12_RESOURCE_DESC sourceDesc=target.color->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
    UINT rowCount=0; UINT64 rowSize=0,totalBytes=0;
    memset(&footprint,0,sizeof(footprint));
    impl->device->GetCopyableFootprints(&sourceDesc,0,1,0,&footprint,&rowCount,&rowSize,&totalBytes);
    if(!totalBytes || rowCount<target.height || rowSize<(UINT64)target.width*4u || totalBytes>(UINT64)SIZE_MAX){
        impl->lastError="The DX12 render-target readback footprint is invalid.";
        return false;
    }
    D3D12_HEAP_PROPERTIES readbackHeap;
    memset(&readbackHeap,0,sizeof(readbackHeap));
    readbackHeap.Type=D3D12_HEAP_TYPE_READBACK;
    readbackHeap.CreationNodeMask=1; readbackHeap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC bufferDesc;
    memset(&bufferDesc,0,sizeof(bufferDesc));
    bufferDesc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width=totalBytes; bufferDesc.Height=1;
    bufferDesc.DepthOrArraySize=1; bufferDesc.MipLevels=1;
    bufferDesc.SampleDesc.Count=1; bufferDesc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    HRESULT hr=impl->device->CreateCommittedResource(&readbackHeap,D3D12_HEAP_FLAG_NONE,&bufferDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,0,IID_PPV_ARGS(&readback));
    if(FAILED(hr)){ impl->setError("Creating a DX12 render-target readback buffer",hr); return false; }

    D3D12_RESOURCE_BARRIER barrier;
    memset(&barrier,0,sizeof(barrier));
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=target.color.Get();
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    impl->recordResourceBarrier(1,&barrier);
    D3D12_TEXTURE_COPY_LOCATION destinationLocation;
    memset(&destinationLocation,0,sizeof(destinationLocation));
    destinationLocation.pResource=readback.Get();
    destinationLocation.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destinationLocation.PlacedFootprint=footprint;
    D3D12_TEXTURE_COPY_LOCATION sourceLocation;
    memset(&sourceLocation,0,sizeof(sourceLocation));
    sourceLocation.pResource=target.color.Get();
    sourceLocation.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    impl->commandList->CopyTextureRegion(&destinationLocation,0,0,0,&sourceLocation,0);
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    impl->recordResourceBarrier(1,&barrier);

    hr=impl->commandList->Close();
    if(FAILED(hr)){ impl->setError("Closing the DX12 command list for render-target readback",hr); impl->frameOpen=false; return false; }
    ID3D12CommandList *lists[1]={impl->commandList.Get()};
    impl->commandQueue->ExecuteCommandLists(1,lists);
    impl->frameOpen=false;
    const UINT frame=impl->frameIndex;
    const UINT64 fenceValue=++impl->nextFenceValue;
    hr=impl->commandQueue->Signal(impl->fence.Get(),fenceValue);
    if(FAILED(hr)){ impl->setError("Signaling the DX12 render-target readback fence",hr); return false; }
    impl->frameFenceValues[frame]=fenceValue;
    if(!impl->waitForFenceValue(fenceValue)) return false;

    void *mapped=0;
    D3D12_RANGE readRange={0,(SIZE_T)totalBytes};
    hr=readback->Map(0,&readRange,&mapped);
    if(FAILED(hr) || !mapped){ impl->setError("Mapping a DX12 render-target readback buffer",FAILED(hr)?hr:E_FAIL); return false; }
    const unsigned char *sourceBytes=(const unsigned char*)mapped+footprint.Offset;
    const bool bgra=sourceDesc.Format==DXGI_FORMAT_B8G8R8A8_UNORM || sourceDesc.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    for(UINT y=0;y<target.height;++y){
        const unsigned char *sourceRow=sourceBytes+(size_t)y*footprint.Footprint.RowPitch;
        unsigned char *destinationRow=rgba+(size_t)y*(size_t)destinationPitch;
        for(UINT x=0;x<target.width;++x){
            const unsigned char *pixel=sourceRow+(size_t)x*4u;
            unsigned char *out=destinationRow+(size_t)x*4u;
            if(bgra){ out[0]=pixel[2]; out[1]=pixel[1]; out[2]=pixel[0]; out[3]=pixel[3]; }
            else memcpy(out,pixel,4);
        }
    }
    D3D12_RANGE writtenRange={0,0};
    readback->Unmap(0,&writtenRange);

    impl->frameTextureUploads[frame].clear();
    impl->frameDynamicResources[frame].clear();
    impl->frameTransientTextures[frame].clear();
    impl->transientTextureDescriptorCursor[frame]=GX_DX12_TRANSIENT_DESCRIPTOR_BASE+frame*GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME;
    impl->releaseFrameMeshBuffers(frame);
    hr=impl->commandAllocators[frame]->Reset();
    if(FAILED(hr)){ impl->setError("Resetting the DX12 allocator after render-target readback",hr); return false; }
    hr=impl->commandList->Reset(impl->commandAllocators[frame].Get(),0);
    impl->resetGraphicsStateCache();
    if(FAILED(hr)){ impl->setError("Reopening the DX12 command list after render-target readback",hr); return false; }
    impl->bindDisplayRenderTargets(false);
    impl->commandList->RSSetViewports(1,&impl->activeViewport);
    impl->commandList->RSSetScissorRects(1,&impl->activeScissor);
    impl->frameOpen=true;
    if(resumeTarget && resumeTarget!=canvas && !beginRenderTarget(resumeTarget)) return false;
    else if(resumeTarget==canvas && !beginRenderTarget(canvas)) return false;
    impl->lastError.clear();
    return true;
}

bool gxRendererDX12::uploadRenderTarget(gxCanvas *canvas,const unsigned char *rgba,int sourcePitch){
    if(!impl || !impl->initialized || impl->deviceLost || !canvas || !rgba){
        if(impl) impl->lastError="DX12 render-target upload received an invalid canvas, source buffer or renderer state.";
        return false;
    }
    std::map<unsigned long long,gxDX12CanvasRenderTarget>::iterator found=
        impl->canvasRenderTargets.find(canvas->getUniqueId());
    if(found==impl->canvasRenderTargets.end() || found->second.pendingRelease){
        impl->lastError="The requested canvas has no active native DX12 render target.";
        return false;
    }
    gxCanvas *resumeTarget=impl->activeRenderTargetCanvas;
    if(impl->activeRenderTargetId && !endRenderTarget()) return false;
    if(impl->frameSubmitted){ impl->lastError="DX12 render-target upload cannot run after frame submission."; return false; }
    if(!impl->frameOpen && !beginFrame()) return false;
    if(!impl->uploadCanvasToRenderTarget(canvas,found->second,rgba,sourcePitch)) return false;
    if(resumeTarget && !beginRenderTarget(resumeTarget)) return false;
    impl->lastError.clear();
    return true;
}

bool gxRendererDX12::readbackDisplay(unsigned char *rgba,int destinationPitch){
    gxCanvas *resumeTarget=0;
    if(impl && impl->activeRenderTargetId && impl->frameOpen){
        resumeTarget=impl->activeRenderTargetCanvas;
        if(!endRenderTarget()) return false;
    }
    // Readback is defined against the HDR scene image. Detach the transparent
    // overlay first; the overlay remains queued for the eventual Flip composite.
    if(impl && impl->frameOpen && impl->overlayActive && !impl->activateSceneAfterOverlay()) return false;
    if(!impl || !impl->initialized || impl->deviceLost || !rgba || impl->width==0 || impl->height==0 ||
       impl->width>UINT_MAX/4u || destinationPitch<(int)(impl->width*4u)){
        if(impl) impl->lastError="DX12 display readback received an invalid destination or renderer state.";
        return false;
    }
    if(impl->frameSubmitted){ impl->lastError="DX12 display readback cannot run after the frame has been submitted for presentation."; return false; }
    if(!impl->frameOpen && !beginFrame()) return false;

    const UINT frame=impl->frameIndex;
    ID3D12Resource *source=impl->hdrSceneTargets[frame].Get();
    if(!source || impl->hdrSceneStates[frame]!=D3D12_RESOURCE_STATE_RENDER_TARGET){
        impl->lastError="The active DX12 HDR scene image is unavailable for readback.";
        return false;
    }
    const D3D12_RESOURCE_DESC sourceDesc=source->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
    UINT rowCount=0;
    UINT64 rowSize=0,totalBytes=0;
    memset(&footprint,0,sizeof(footprint));
    impl->device->GetCopyableFootprints(&sourceDesc,0,1,0,&footprint,&rowCount,&rowSize,&totalBytes);
    if(!totalBytes || rowCount<impl->height || rowSize<(UINT64)impl->width*8u || totalBytes>(UINT64)SIZE_MAX){
        impl->lastError="The DX12 HDR display readback footprint is invalid.";
        return false;
    }

    D3D12_HEAP_PROPERTIES readbackHeap;
    memset(&readbackHeap,0,sizeof(readbackHeap));
    readbackHeap.Type=D3D12_HEAP_TYPE_READBACK;
    readbackHeap.CreationNodeMask=1;
    readbackHeap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC bufferDesc;
    memset(&bufferDesc,0,sizeof(bufferDesc));
    bufferDesc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width=totalBytes;
    bufferDesc.Height=1;
    bufferDesc.DepthOrArraySize=1;
    bufferDesc.MipLevels=1;
    bufferDesc.SampleDesc.Count=1;
    bufferDesc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    HRESULT hr=impl->device->CreateCommittedResource(&readbackHeap,D3D12_HEAP_FLAG_NONE,&bufferDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,0,IID_PPV_ARGS(&readback));
    if(FAILED(hr)){ impl->setError("Creating the DX12 HDR display readback buffer",hr); return false; }

    D3D12_RESOURCE_BARRIER barrier;
    memset(&barrier,0,sizeof(barrier));
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=source;
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    impl->recordResourceBarrier(1,&barrier);
    D3D12_TEXTURE_COPY_LOCATION destinationLocation;
    memset(&destinationLocation,0,sizeof(destinationLocation));
    destinationLocation.pResource=readback.Get();
    destinationLocation.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destinationLocation.PlacedFootprint=footprint;
    D3D12_TEXTURE_COPY_LOCATION sourceLocation;
    memset(&sourceLocation,0,sizeof(sourceLocation));
    sourceLocation.pResource=source;
    sourceLocation.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sourceLocation.SubresourceIndex=0;
    impl->commandList->CopyTextureRegion(&destinationLocation,0,0,0,&sourceLocation,0);
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
    impl->recordResourceBarrier(1,&barrier);

    hr=impl->commandList->Close();
    if(FAILED(hr)){ impl->setError("Closing the DX12 command list for HDR display readback",hr); impl->frameOpen=false; return false; }
    ID3D12CommandList *lists[1]={impl->commandList.Get()};
    impl->commandQueue->ExecuteCommandLists(1,lists);
    impl->frameOpen=false;
    const UINT64 fenceValue=++impl->nextFenceValue;
    hr=impl->commandQueue->Signal(impl->fence.Get(),fenceValue);
    if(FAILED(hr)){ impl->setError("Signaling the DX12 HDR display readback fence",hr); return false; }
    impl->frameFenceValues[frame]=fenceValue;
    if(!impl->waitForFenceValue(fenceValue)) return false;

    void *mapped=0;
    D3D12_RANGE readRange={0,(SIZE_T)totalBytes};
    hr=readback->Map(0,&readRange,&mapped);
    if(FAILED(hr) || !mapped){ impl->setError("Mapping the DX12 HDR display readback buffer",FAILED(hr)?hr:E_FAIL); return false; }
    const unsigned char *sourceBytes=(const unsigned char*)mapped+footprint.Offset;
    for(UINT y=0;y<impl->height;++y){
        const unsigned short *sourceRow=(const unsigned short*)(sourceBytes+(size_t)y*footprint.Footprint.RowPitch);
        unsigned char *destinationRow=rgba+(size_t)y*destinationPitch;
        for(UINT x=0;x<impl->width;++x){
            const unsigned short *pixel=sourceRow+(size_t)x*4u;
            unsigned char *out=destinationRow+(size_t)x*4u;
            for(int channel=0;channel<4;++channel){
                float value=gxDX12HalfToFloat(pixel[channel]);
                if(!(value>0.0f)) value=0.0f;
                if(value>1.0f) value=1.0f;
                out[channel]=(unsigned char)(value*255.0f+0.5f);
            }
        }
    }
    D3D12_RANGE writtenRange={0,0};
    readback->Unmap(0,&writtenRange);

    // Reclaim only the now-fenced transient allocations before reopening this
    // frame slot's command allocator. The HDR image remains in RENDER_TARGET.
    impl->frameTextureUploads[frame].clear();
    impl->frameDynamicResources[frame].clear();
    impl->frameTransientTextures[frame].clear();
    impl->transientTextureDescriptorCursor[frame]=GX_DX12_TRANSIENT_DESCRIPTOR_BASE+
        frame*GX_DX12_TRANSIENT_DESCRIPTORS_PER_FRAME;
    impl->releaseFrameMeshBuffers(frame);
    hr=impl->commandAllocators[frame]->Reset();
    if(FAILED(hr)){ impl->setError("Resetting the DX12 allocator after HDR display readback",hr); return false; }
    hr=impl->commandList->Reset(impl->commandAllocators[frame].Get(),0);
    impl->resetGraphicsStateCache();
    if(FAILED(hr)){ impl->setError("Reopening the DX12 command list after HDR display readback",hr); return false; }
    impl->bindDisplayRenderTargets(false);
    impl->commandList->RSSetViewports(1,&impl->activeViewport);
    impl->commandList->RSSetScissorRects(1,&impl->activeScissor);
    impl->frameOpen=true;
    if(resumeTarget && !beginRenderTarget(resumeTarget)) return false;
    impl->lastError.clear();
    return true;
}

bool gxRendererDX12::uploadDisplay(const unsigned char *rgba,int sourcePitch){
    gxCanvas *resumeTarget=0;
    if(impl && impl->activeRenderTargetId && impl->frameOpen){
        resumeTarget=impl->activeRenderTargetCanvas;
        if(!endRenderTarget()) return false;
    }
    // Pixel uploads update the HDR scene target, never the separate HUD layer.
    if(impl && impl->frameOpen && impl->overlayActive && !impl->activateSceneAfterOverlay()) return false;
    if(!impl || !impl->initialized || impl->deviceLost || !rgba || impl->width==0 || impl->height==0 ||
       impl->width>UINT_MAX/4u || sourcePitch<(int)(impl->width*4u)){
        if(impl) impl->lastError="DX12 display upload received an invalid source or renderer state.";
        return false;
    }
    if(impl->frameSubmitted){ impl->lastError="DX12 display upload cannot run after the frame has been submitted for presentation."; return false; }
    if(!impl->frameOpen && !beginFrame()) return false;

    ID3D12Resource *destination=impl->hdrSceneTargets[impl->frameIndex].Get();
    if(!destination || impl->hdrSceneStates[impl->frameIndex]!=D3D12_RESOURCE_STATE_RENDER_TARGET){
        impl->lastError="The active DX12 HDR scene image is unavailable for upload.";
        return false;
    }
    const D3D12_RESOURCE_DESC destinationDesc=destination->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
    UINT rowCount=0;
    UINT64 rowSize=0,totalBytes=0;
    memset(&footprint,0,sizeof(footprint));
    impl->device->GetCopyableFootprints(&destinationDesc,0,1,0,&footprint,&rowCount,&rowSize,&totalBytes);
    if(!totalBytes || rowCount<impl->height || rowSize<(UINT64)impl->width*8u || totalBytes>(UINT64)SIZE_MAX){
        impl->lastError="The DX12 HDR display upload footprint is invalid.";
        return false;
    }

    D3D12_HEAP_PROPERTIES uploadHeap;
    memset(&uploadHeap,0,sizeof(uploadHeap));
    uploadHeap.Type=D3D12_HEAP_TYPE_UPLOAD;
    uploadHeap.CreationNodeMask=1;
    uploadHeap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC bufferDesc;
    memset(&bufferDesc,0,sizeof(bufferDesc));
    bufferDesc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Width=totalBytes;
    bufferDesc.Height=1;
    bufferDesc.DepthOrArraySize=1;
    bufferDesc.MipLevels=1;
    bufferDesc.SampleDesc.Count=1;
    bufferDesc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> upload;
    HRESULT hr=impl->device->CreateCommittedResource(&uploadHeap,D3D12_HEAP_FLAG_NONE,&bufferDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,0,IID_PPV_ARGS(&upload));
    if(FAILED(hr)){ impl->setError("Creating the DX12 HDR display upload buffer",hr); return false; }
    void *mapped=0;
    D3D12_RANGE readRange={0,0};
    hr=upload->Map(0,&readRange,&mapped);
    if(FAILED(hr) || !mapped){ impl->setError("Mapping the DX12 HDR display upload buffer",FAILED(hr)?hr:E_FAIL); return false; }
    unsigned char *destinationBytes=(unsigned char*)mapped+footprint.Offset;
    for(UINT y=0;y<impl->height;++y){
        unsigned short *destinationRow=(unsigned short*)(destinationBytes+(size_t)y*footprint.Footprint.RowPitch);
        const unsigned char *sourceRow=rgba+(size_t)y*sourcePitch;
        for(UINT x=0;x<impl->width;++x){
            const unsigned char *pixel=sourceRow+(size_t)x*4u;
            unsigned short *out=destinationRow+(size_t)x*4u;
            out[0]=gxDX12FloatToHalf((float)pixel[0]/255.0f);
            out[1]=gxDX12FloatToHalf((float)pixel[1]/255.0f);
            out[2]=gxDX12FloatToHalf((float)pixel[2]/255.0f);
            out[3]=gxDX12FloatToHalf((float)pixel[3]/255.0f);
        }
    }
    D3D12_RANGE writtenRange={0,(SIZE_T)totalBytes};
    upload->Unmap(0,&writtenRange);

    D3D12_RESOURCE_BARRIER barrier;
    memset(&barrier,0,sizeof(barrier));
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource=destination;
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    impl->recordResourceBarrier(1,&barrier);
    D3D12_TEXTURE_COPY_LOCATION destinationLocation;
    memset(&destinationLocation,0,sizeof(destinationLocation));
    destinationLocation.pResource=destination;
    destinationLocation.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destinationLocation.SubresourceIndex=0;
    D3D12_TEXTURE_COPY_LOCATION sourceLocation;
    memset(&sourceLocation,0,sizeof(sourceLocation));
    sourceLocation.pResource=upload.Get();
    sourceLocation.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sourceLocation.PlacedFootprint=footprint;
    impl->commandList->CopyTextureRegion(&destinationLocation,0,0,0,&sourceLocation,0);
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
    impl->recordResourceBarrier(1,&barrier);
    impl->frameDynamicResources[impl->frameIndex].push_back(upload);
    if(resumeTarget && !beginRenderTarget(resumeTarget)) return false;
    impl->lastError.clear();
    return true;
}

bool gxRendererDX12::present(bool waitForVSync){
    if(!impl || !impl->initialized || impl->deviceLost) return false;
    // Support a Flip with no preceding 3D scene or 2D draw by submitting a
    // clear-only frame. Most Blitz3D frames already have an open scene list.
    if(!impl->frameOpen && !impl->frameSubmitted && !beginFrame()) return false;
    // gxScene::end deliberately leaves the command list open: BlitzBasic 2D
    // calls commonly follow RenderWorld and must be appended before Flip.
    if(impl->frameOpen && !endFrame()) return false;
    if(!impl->frameSubmitted) return false;

    const UINT submittedFrame=impl->frameIndex;
    LARGE_INTEGER profilerPresentStart,profilerPresentEnd;
    if(impl->profilerAvailable) QueryPerformanceCounter(&profilerPresentStart);
    HRESULT result = impl->swapChain->Present(waitForVSync ? 1 : 0, 0);
    if(FAILED(result)){
        impl->setError("IDXGISwapChain::Present", result);
        return false;
    }

    UINT64 value = ++impl->nextFenceValue;
    result = impl->commandQueue->Signal(impl->fence.Get(), value);
    if(FAILED(result)){
        impl->setError("ID3D12CommandQueue::Signal", result);
        return false;
    }
    if(impl->profilerAvailable){
        QueryPerformanceCounter(&profilerPresentEnd);
        impl->profilerPresentMs[submittedFrame]=impl->profilerElapsedMs(profilerPresentStart,profilerPresentEnd);
    }
    impl->frameFenceValues[impl->frameIndex] = value;
    impl->frameSubmitted = false;
    impl->frameIndex = impl->swapChain->GetCurrentBackBufferIndex();

    if(impl->pendingResize){
        const int pendingWidth = impl->pendingWidth;
        const int pendingHeight = impl->pendingHeight;
        impl->pendingResize = false;
        impl->pendingWidth = impl->pendingHeight = 0;
        if(!resize(pendingWidth, pendingHeight)) return false;
    }
    return true;
}

void gxRendererDX12::suspend(){
    if(!impl || !impl->initialized) return;
    impl->suspended = true;
    // The open command list is discarded on suspend. Keep CPU-side state in
    // sync with the GPU's last submitted state by retiring any active target
    // before closing that unsubmitted list.
    if(impl->frameOpen && impl->activeRenderTargetId) endRenderTarget();
    if(impl->frameOpen){
        impl->commandList->Close();
        impl->frameOpen = false;
    }
    if(!impl->deviceLost && impl->waitForGPU()) impl->frameSubmitted = false;
}

bool gxRendererDX12::resume(){
    if(!impl) return false;
    if(impl->deviceLost || !impl->initialized) return recover();
    impl->suspended = false;
    return true;
}

bool gxRendererDX12::isDeviceLost() const{
    return impl ? impl->deviceLost : false;
}

gxRendererCapabilities gxRendererDX12::getCapabilities() const{
    gxRendererCapabilities capabilities;
    if(impl && impl->initialized){
        capabilities.hardwareAcceleration = impl->hardwareAcceleration;
        capabilities.windowed = true;
        capabilities.fullscreen = false;
        capabilities.depthBuffer = true;
        capabilities.renderToTexture = true;
        capabilities.maxTextureSize = 16384;
        capabilities.maxTextureStages = 8;
    }
    return capabilities;
}

const char *gxRendererDX12::getLastError() const{
    if(!impl) return "The DirectX 12 renderer is not available.";
    return impl->lastError.c_str();
}

std::string gxRendererDX12::takeProfilerReport(){
    return impl ? impl->takeProfilerReport() : std::string();
}
