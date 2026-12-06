#include "std.h"
#include "gxfont.h"

#include "gxcanvas.h"
#include "gxgraphics.h"
#include "gxutf8.h"

#include <inttypes.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

gxFont::gxFont(FT_Library ftLibrary, gxGraphics *gfx, const std::string& fn, int h) {
    graphics = gfx;
    filename = fn;
    height = h;
    flags = 0;
    freeTypeFace = 0;
    tempCanvas = nullptr;
    valid = false;

    glyphData.clear();
    atlases.clear();
    if(!ftLibrary || filename.empty() || height<=0) return;
    if(FT_New_Face(ftLibrary,filename.c_str(),0,&freeTypeFace)!=0 || !freeTypeFace){
        freeTypeFace=0;
        return;
    }
    if(FT_Set_Pixel_Sizes(freeTypeFace,0,(FT_UInt)height)!=0){
        FT_Done_Face(freeTypeFace);
        freeTypeFace=0;
        return;
    }
    valid = true;

    glyphHeight = height;
    renderAtlas('T');
    std::map<int,GlyphData>::iterator it = glyphData.find('T');
    if (it!=glyphData.end()) {
        const GlyphData& gd = it->second;
        if(gd.srcRect[3]>0) glyphHeight = gd.srcRect[3];
        glyphRenderOffset = -gd.drawOffset[1];
    }

    tCanvasHeight = (glyphHeight*40)/10;
    if(tCanvasHeight<1) tCanvasHeight=1;
    glyphRenderBaseline = (glyphHeight*3/10);
    glyphRenderOffset += glyphRenderBaseline;
}

gxFont::~gxFont() {
    if(tempCanvas){ graphics->freeCanvas(tempCanvas); tempCanvas=nullptr; }
    for (size_t i=0;i<atlases.size();++i) graphics->freeCanvas(atlases[i]);
    atlases.clear();
    if(freeTypeFace){ FT_Done_Face(freeTypeFace); freeTypeFace=0; }
}

const int transparentPixel = 0x4A412A;
const int opaquePixel = 0xffffff;

void gxFont::renderAtlas(int chr) {
    if(!valid || !freeTypeFace || chr<0 || chr>0x10ffff) return;
    bool needsNewAtlas = false;

    int startChr = chr-1024;
    if (startChr<0) { startChr = 0; }
    int endChr = startChr+2048;

    bool* buffer = nullptr;
    int x = -1; int y = -1;
    int maxHeight = -1;
    for (int i=startChr;i<endChr;i++) {
        std::map<int,GlyphData>::iterator it = glyphData.find(i);
        if (it==glyphData.end()) {
            long glyphIndex = FT_Get_Char_Index(freeTypeFace,i);
            if(FT_Load_Glyph(freeTypeFace,(FT_UInt)glyphIndex,FT_LOAD_TARGET_MONO)!=0){
                GlyphData gd; memset(&gd,0,sizeof(gd)); gd.atlasIndex=-1;
                glyphData.emplace(i,gd);
                continue;
            }
            if (glyphIndex != 0 && FT_Render_Glyph(freeTypeFace->glyph,FT_RENDER_MODE_MONO)==0) {
                unsigned char* glyphBuffer = freeTypeFace->glyph->bitmap.buffer;
                int glyphPitch = freeTypeFace->glyph->bitmap.pitch;
                int absoluteGlyphPitch = glyphPitch<0 ? -glyphPitch : glyphPitch;
                int glyphWidth = freeTypeFace->glyph->bitmap.width;
                int glyphHeight = freeTypeFace->glyph->bitmap.rows;

                if (glyphWidth>0 && glyphHeight>0) {
                    if (buffer==nullptr) {
                        buffer = new bool[atlasDims*atlasDims];
                        for (int j=0;j<atlasDims*atlasDims;j++) {
                            buffer[j]=false;
                        }
                        x=1; y=1; maxHeight=0;
                    }

                    if (x+glyphWidth+1>atlasDims-1) {
                        x=1; y+=maxHeight+1;
                        maxHeight = 0;
                    }
                    if(glyphWidth+2>=atlasDims || glyphHeight+2>=atlasDims){
                        GlyphData gd; memset(&gd,0,sizeof(gd)); gd.atlasIndex=-1;
                        gd.horizontalAdvance=freeTypeFace->glyph->metrics.horiAdvance>>6;
                        glyphData.emplace(i,gd);
                        continue;
                    }
                    if (y+glyphHeight+1>atlasDims-1) {
                        needsNewAtlas = true;
                        break;
                    }
                    if (glyphHeight>maxHeight) { maxHeight = glyphHeight; }

                    // FreeType permits negative bitmap pitch. Walk rows rather
                    // than assuming a positive byte stride.
                    if(absoluteGlyphPitch<(glyphWidth+7)/8 || !glyphBuffer){
                        GlyphData gd; memset(&gd,0,sizeof(gd)); gd.atlasIndex=-1;
                        gd.horizontalAdvance=freeTypeFace->glyph->metrics.horiAdvance>>6;
                        glyphData.emplace(i,gd);
                        continue;
                    }
                    for(int row=0;row<glyphHeight;++row){
                        const int sourceRow=(glyphPitch>=0)?row:(glyphHeight-1-row);
                        const unsigned char *source=glyphBuffer+(size_t)sourceRow*(size_t)absoluteGlyphPitch;
                        for(int column=0;column<glyphWidth;++column){
                            const bool set=(source[column>>3]&(0x80>>(column&7)))!=0;
                            buffer[(x+column)+(y+row)*atlasDims]=set;
                        }
                    }

                    GlyphData gd;
                    gd.atlasIndex = (int)atlases.size();
                    gd.horizontalAdvance = freeTypeFace->glyph->metrics.horiAdvance>>6;
                    gd.drawOffset[0] = -freeTypeFace->glyph->bitmap_left;
                    gd.drawOffset[1] = freeTypeFace->glyph->bitmap_top-((height*10)/14);
                    gd.srcRect[0] = x;
                    gd.srcRect[1] = y;
                    gd.srcRect[2] = glyphWidth;
                    gd.srcRect[3] = glyphHeight;

                    if (glyphWidth > maxWidth) { maxWidth = glyphWidth; }

                    x+=glyphWidth+1;

                    glyphData.emplace(i,gd);
                } else {
                    GlyphData gd;
                    gd.atlasIndex = -1;
                    gd.horizontalAdvance = freeTypeFace->glyph->metrics.horiAdvance>>6;
                    glyphData.emplace(i,gd);
                }
            } else {
                GlyphData gd; memset(&gd,0,sizeof(gd));
                gd.atlasIndex = -1;
                gd.horizontalAdvance = freeTypeFace->glyph->metrics.horiAdvance>>6;
                glyphData.emplace(i,gd);
            }
        }
    }

    if (buffer!=nullptr) {
        // Glyphs allocated in this batch refer to the next atlas slot. If the
        // backing canvas cannot be created/locked, erase those entries so a
        // later Text call can retry instead of indexing a nonexistent atlas.
        const int pendingAtlasIndex=(int)atlases.size();
        gxCanvas* newAtlas = graphics->createCanvas(atlasDims, atlasDims, 0);
        if(!newAtlas || !newAtlas->lock()){
            if(newAtlas) graphics->freeCanvas(newAtlas);
            for(std::map<int,GlyphData>::iterator it=glyphData.begin();it!=glyphData.end();){
                if(it->second.atlasIndex==pendingAtlasIndex) it=glyphData.erase(it);
                else ++it;
            }
            delete[] buffer;
            return;
        }
        for (int y=0;y<atlasDims;y++) {
            for (int x=0;x<atlasDims;x++) {
                newAtlas->setPixelFast(x,y,buffer[x+(y*atlasDims)] ? opaquePixel : transparentPixel);
            }
        }
        // Read the stored/format-converted background pixel while the atlas is
        // still locked. The DX12 color key must match the actual surface value
        // even when the display pixel format quantizes RGB channels.
        if(!glyphBackgroundColorValid){
            glyphBackgroundColor=newAtlas->getPixelFast(0,0)&0x00ffffff;
            glyphBackgroundColorValid=true;
        }
        newAtlas->unlock();
        newAtlas->setMask( 0xffffff );
        newAtlas->backup();
        atlases.push_back(newAtlas);
        delete[] buffer;
    }

    if (needsNewAtlas) {
        // If a single glyph cannot fit even in an empty atlas, leave a safe
        // zero-area glyph entry rather than recursing forever.
        if(glyphData.find(chr)==glyphData.end() && atlases.empty()){
            GlyphData gd; memset(&gd,0,sizeof(gd)); gd.atlasIndex=-1;
            glyphData.emplace(chr,gd);
        }else if(glyphData.find(chr)==glyphData.end()) renderAtlas(chr);
    }
}

void gxFont::render(gxCanvas *dest,unsigned color_argb,int x,int y,const std::string& text) {
    if(!valid || !dest || text.empty()) return;
    int width=stringWidth( text );
    if(width<=0) return;

    // DX12 text fast path: submit glyph quads directly from persistent
    // FreeType atlas textures. The legacy path below composes every string
    // into a mutable scratch canvas, which forced a new immutable GPU texture
    // snapshot for each Text call in the same frame.
    if(graphics && graphics->isDX12DisplayCanvas(dest)){
        int originX=0,originY=0;
        dest->getOrigin(&originX,&originY);
        const unsigned int glyphColor=color_argb;
        const unsigned int glyphBackground=glyphBackgroundColorValid ?
            (glyphBackgroundColor&0x00ffffff) : ((unsigned int)transparentPixel&0x00ffffff);
        std::vector<gxDX12Vertex2D> &vertices=dx12TextVertices;
        vertices.clear();
        if(vertices.capacity()<text.size()*6) vertices.reserve(text.size()*6);
        int activeAtlas=-1;
        int textX=0;
        int dirtyLeft=0,dirtyTop=0,dirtyRight=0,dirtyBottom=0;
        bool hasDirty=false;
        bool submitted=true;

        const float atlasWidth=(float)atlasDims;
        const float atlasHeight=(float)atlasDims;
        for(size_t i=0;i<text.size();){
            const int codepointLen=UTF8::measureCodepoint(text[i]);
            const int chr=UTF8::decodeCharacter(text.c_str(),(int)i);
            std::map<int,GlyphData>::iterator it=glyphData.find(chr);
            if(it==glyphData.end()){
                renderAtlas(chr);
                it=glyphData.find(chr);
            }
            if(it!=glyphData.end()){
                const GlyphData &gd=it->second;
                if(gd.atlasIndex>=0 && gd.atlasIndex<(int)atlases.size() &&
                   gd.srcRect[2]>0 && gd.srcRect[3]>0){
                    if(activeAtlas!=-1 && activeAtlas!=gd.atlasIndex && !vertices.empty()){
                        submitted=graphics->drawDX12(dest,&vertices[0],(int)vertices.size(),
                            atlases[activeAtlas],glyphBackground,true,true,true);
                        vertices.clear();
                        if(!submitted) break;
                    }
                    activeAtlas=gd.atlasIndex;
                    // Match the old temporary text canvas clipping before
                    // mapping glyph pixels directly to the destination.
                    int localLeft=textX-gd.drawOffset[0];
                    int localTop=glyphRenderBaseline-gd.drawOffset[1];
                    int sourceLeft=0,sourceTop=0;
                    int sourceRight=gd.srcRect[2],sourceBottom=gd.srcRect[3];
                    if(localLeft<0){ sourceLeft=-localLeft; localLeft=0; }
                    if(localTop<0){ sourceTop=-localTop; localTop=0; }
                    if(localLeft+sourceRight>width) sourceRight=width-localLeft;
                    if(localTop+sourceBottom>tCanvasHeight) sourceBottom=tCanvasHeight-localTop;
                    if(sourceRight>sourceLeft && sourceBottom>sourceTop){
                        const float x0=(float)(x+originX+localLeft);
                        const float y0=(float)(y+originY-glyphRenderOffset+localTop);
                        const float x1=x0+(float)(sourceRight-sourceLeft);
                        const float y1=y0+(float)(sourceBottom-sourceTop);
                        const float u0=(float)(gd.srcRect[0]+sourceLeft)/atlasWidth;
                        const float v0=(float)(gd.srcRect[1]+sourceTop)/atlasHeight;
                        const float u1=(float)(gd.srcRect[0]+sourceRight)/atlasWidth;
                        const float v1=(float)(gd.srcRect[1]+sourceBottom)/atlasHeight;
                        gxDX12Vertex2D a={x0,y0,u0,v0,glyphColor};
                        gxDX12Vertex2D b={x1,y0,u1,v0,glyphColor};
                        gxDX12Vertex2D c={x1,y1,u1,v1,glyphColor};
                        gxDX12Vertex2D d={x0,y1,u0,v1,glyphColor};
                        vertices.push_back(a); vertices.push_back(b); vertices.push_back(c);
                        vertices.push_back(a); vertices.push_back(c); vertices.push_back(d);
                        const int il=(int)x0,itop=(int)y0;
                        const int ir=(int)x1,ib=(int)y1;
                        if(!hasDirty){ dirtyLeft=il;dirtyTop=itop;dirtyRight=ir;dirtyBottom=ib;hasDirty=true; }
                        else {
                            if(il<dirtyLeft)dirtyLeft=il;
                            if(itop<dirtyTop)dirtyTop=itop;
                            if(ir>dirtyRight)dirtyRight=ir;
                            if(ib>dirtyBottom)dirtyBottom=ib;
                        }
                    }
                }
                textX+=gd.horizontalAdvance;
            }
            i+=(size_t)((codepointLen>0)?codepointLen:1);
        }
        if(submitted && activeAtlas>=0 && !vertices.empty()){
            submitted=graphics->drawDX12(dest,&vertices[0],(int)vertices.size(),
                atlases[activeAtlas],glyphBackground,true,true,true);
        }
        if(submitted && hasDirty && dirtyRight>dirtyLeft && dirtyBottom>dirtyTop){
            RECT dirty={dirtyLeft,dirtyTop,dirtyRight,dirtyBottom};
            if(dest->clip(&dirty)) dest->damage(dirty);
        }
        return;
    }
    if( tempCanvas == nullptr || width>tempCanvas->getWidth() ){
        graphics->freeCanvas( tempCanvas );
        tempCanvas=graphics->createCanvas( width,tCanvasHeight,0 );
        if(!tempCanvas) return;
        tempCanvas->setMask(transparentPixel);
    }

    if( (color_argb&0xffffff)==transparentPixel ) { color_argb++; }
    tempCanvas->setColor( transparentPixel );
    tempCanvas->rect( 0,0,width,tCanvasHeight,true );
    tempCanvas->setColor( color_argb );

    int t_x = 0;

    for (int i=0;i<text.size();) {
        int codepointLen = UTF8::measureCodepoint(text[i]);
        int chr = UTF8::decodeCharacter(text.c_str(), i);
        std::map<int,GlyphData>::iterator it = glyphData.find(chr);
        if (it==glyphData.end()) {
            renderAtlas(chr);
            it = glyphData.find(chr);
        }

        if (it!=glyphData.end()) {
            const GlyphData& gd = it->second;

            if (gd.atlasIndex>=0) {
                tempCanvas->rect( t_x - gd.drawOffset[0],glyphRenderBaseline-gd.drawOffset[1],gd.srcRect[2],gd.srcRect[3],true );
                tempCanvas->blit( t_x - gd.drawOffset[0],glyphRenderBaseline-gd.drawOffset[1],atlases[gd.atlasIndex],gd.srcRect[0],gd.srcRect[1],gd.srcRect[2],gd.srcRect[3],false );
            }
            t_x += gd.horizontalAdvance;
        }
        i+=codepointLen;
    }

    dest->blit( x,y-glyphRenderOffset,tempCanvas,0,0,width,tCanvasHeight,false );
}

int gxFont::charWidth(int chr) {
    if(!valid) return 0;
    std::map<int, GlyphData>::iterator it = glyphData.find(chr);
    if (it == glyphData.end()) { renderAtlas(chr); it = glyphData.find(chr); }
    return it!=glyphData.end() ? it->second.srcRect[2] : 0;
}

int gxFont::charAdvance(int chr) {
    if(!valid) return 0;
    std::map<int, GlyphData>::iterator it = glyphData.find(chr);
    if (it == glyphData.end()) {
        renderAtlas(chr);
        it = glyphData.find(chr);
    }
    return it != glyphData.end() ? it->second.horizontalAdvance : 0;
}

int gxFont::stringWidth(const std::string& text) {
    if(!valid) return 0;
    int width = 0;

    for (int i = 0; i < text.size();) {
        int codepointLen = UTF8::measureCodepoint(text[i]);
        int chr = UTF8::decodeCharacter(text.c_str(), i);
        std::map<int, GlyphData>::iterator it = glyphData.find(chr);
        if (it == glyphData.end()) {
            renderAtlas(chr);
            it = glyphData.find(chr);
        }

        if (it != glyphData.end()) {
            width += it->second.horizontalAdvance;
        }
        i+=codepointLen;
    }

    return width;
}

int gxFont::getWidth()const {
    return maxWidth;
}

int gxFont::getHeight()const {
    return glyphHeight;
}

int gxFont::getRenderOffset()const {
    return glyphRenderOffset;
}

int gxFont::getWidth( const std::string &text ) {
    return stringWidth(text);
}

bool gxFont::isPrintable( int chr )const{
    return valid && glyphData.find(chr) != glyphData.end();
}
