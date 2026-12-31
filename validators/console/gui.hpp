#pragma once
#include <string>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <ft2build.h>
#include FT_FREETYPE_H
#include "brand_pixels.hpp"
#include <switch.h>

extern "C" {
extern const unsigned char romm_font_regular_start[], romm_font_regular_end[];
extern const unsigned char romm_font_bold_start[], romm_font_bold_end[];
extern const unsigned char romm_font_mono_start[], romm_font_mono_end[];
}

namespace gui {
static constexpr int W=1280,H=720;
static constexpr uint32_t bg=0x181b25,card=0x262b39,accent=0x7661c9,fg=0xf2f4ff,muted=0xa9b1c6,green=0x53d6a0;
static std::vector<uint32_t> pixels;
static std::vector<std::string> log;
static bool ready=false;
static Framebuffer fb;
static FT_Library library{};
static FT_Face regular{},bold{},mono{};
static int width=1280,height=720;
static bool requested_docked=false;
static int px(int logical){return logical*width/W;}
static void set_resolution(){
    const bool docked=appletGetOperationMode()==AppletOperationMode_Console;
    int w=docked?1920:1280,h=docked?1080:720;
    if(ready&&docked==requested_docked)return;
    requested_docked=docked;
    if(ready){framebufferClose(&fb);ready=false;}
    width=w;height=h;
    if(R_FAILED(framebufferCreate(&fb,nwindowGetDefault(),width,height,PIXEL_FORMAT_RGBA_8888,2))){
        width=1280;height=720;
        if(R_FAILED(framebufferCreate(&fb,nwindowGetDefault(),width,height,PIXEL_FORMAT_RGBA_8888,2)))
            throw std::runtime_error("Unable to create native framebuffer");
    }
    framebufferMakeLinear(&fb);
    pixels.resize(size_t(width)*height);
    ready=true;
}
static void shutdown(){
    if(ready){framebufferClose(&fb);ready=false;}
    if(mono)FT_Done_Face(mono);
    if(bold)FT_Done_Face(bold);
    if(regular)FT_Done_Face(regular);
    if(library)FT_Done_FreeType(library);
}
static void init(){
    if(FT_Init_FreeType(&library))throw std::runtime_error("FreeType unavailable");
    auto face=[](const unsigned char* start,const unsigned char* end,FT_Face* out){
        if(FT_New_Memory_Face(library,start,static_cast<FT_Long>(end-start),0,out))
            throw std::runtime_error("Unable to load validator font");
    };
    face(romm_font_regular_start,romm_font_regular_end,&regular);
    face(romm_font_bold_start,romm_font_bold_end,&bold);
    face(romm_font_mono_start,romm_font_mono_end,&mono);
    set_resolution();
}
static void rect(int x,int y,int w,int h,uint32_t c){
    int x0=std::max(0,px(x)),x1=std::min(width,px(x+w));
    int y0=std::max(0,px(y)),y1=std::min(height,px(y+h));
    for(int j=y0;j<y1;++j)
        std::fill(pixels.begin()+j*width+x0,pixels.begin()+j*width+x1,c);
}
static uint32_t blend(uint32_t base,uint32_t color,unsigned alpha){
    uint32_t out=0;
    for(unsigned shift:{0u,8u,16u}){
        unsigned a=(base>>shift)&255,b=(color>>shift)&255;
        out|=((a*(255-alpha)+b*alpha+127)/255)<<shift;
    }
    return out;
}
static uint32_t next_codepoint(const std::string& str,size_t& pos){
    unsigned char first=str[pos++];
    if(first<128)return first;
    unsigned extra=first>=0xf0&&first<=0xf4?3:first>=0xe0&&first<=0xef?2:first>=0xc2&&first<=0xdf?1:0;
    if(!extra||pos+extra>str.size())return 0xfffd;
    uint32_t cp=first&((1u<<(6-extra))-1);
    for(unsigned i=0;i<extra;++i){
        unsigned char c=str[pos];
        if((c&0xc0)!=0x80)return 0xfffd;
        ++pos;cp=(cp<<6)|(c&63);
    }
    if(cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)||cp<(extra==1?0x80u:extra==2?0x800u:0x10000u))return 0xfffd;
    return cp;
}
static FT_UInt glyph(FT_Face face,uint32_t cp){
    auto index=FT_Get_Char_Index(face,cp);
    return index?index:FT_Get_Char_Index(face,0xfffd);
}
static void text(int x,int y,const std::string& s,uint32_t color=fg,int size=23,
                 FT_Face face=nullptr,int limit=W){
    if(!face)face=regular;
    FT_Set_Pixel_Sizes(face,0,px(size));
    int pen=px(x),baseline=px(y)+int(face->size->metrics.ascender>>6);
    FT_UInt previous=0;
    for(size_t pos=0;pos<s.size();){
        auto cp=next_codepoint(s,pos);
        if(cp<32)cp=' ';
        auto index=glyph(face,cp);
        if(previous&&index&&FT_HAS_KERNING(face)){
            FT_Vector delta{};FT_Get_Kerning(face,previous,index,FT_KERNING_DEFAULT,&delta);pen+=int(delta.x>>6);
        }
        if(FT_Load_Glyph(face,index,FT_LOAD_RENDER|FT_LOAD_TARGET_NORMAL))continue;
        auto slot=face->glyph;
        if(pen+int(slot->advance.x>>6)>px(limit))break;
        const auto& b=slot->bitmap;
        int left=pen+slot->bitmap_left,top=baseline-slot->bitmap_top;
        for(unsigned j=0;j<b.rows;++j)for(unsigned i=0;i<b.width;++i){
            int xx=left+int(i),yy=top+int(j);
            if(xx<0||xx>=width||yy<0||yy>=height)continue;
            const auto* row=b.pitch>=0?b.buffer+j*b.pitch:b.buffer+(b.rows-1-j)*(-b.pitch);
            auto& target=pixels[size_t(yy)*width+xx];
            target=blend(target,color,row[i]);
        }
        pen+=int(slot->advance.x>>6);previous=index;
    }
}
static void present(){
    if(!ready)return;
    u32 stride=0;auto* p=static_cast<uint32_t*>(framebufferBegin(&fb,&stride));
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){
        auto c=pixels[size_t(y)*width+x];
        p[y*(stride/4)+x]=0xff000000|((c&255)<<16)|(c&0xff00)|((c>>16)&255);
    }
    framebufferEnd(&fb);
}
static void header(const std::string& subtitle){
    set_resolution();
    rect(0,0,W,H,bg);rect(0,0,W,136,card);
    const int size=px(104),x0=px(30),y0=px(16);
    for(int y=0;y<size;++y)for(int x=0;x<size;++x)
        pixels[(y+y0)*width+x+x0]=(width==1920?brand_logo_156:brand_logo_104)[y*size+x];
    text(158,24,"RomM-On-Demand",fg,39,bold);
    text(158,78,"Engine Validator 1.2.0 | "+subtitle,muted,24);
}
static void footer(const std::string& s){
    rect(0,662,W,58,card);text(32,676,s,muted,24);
}
static void form(const std::vector<std::string>& labels,const std::vector<std::string>& values,
                 unsigned selected,const std::string& hint){
    header("Connection");
    for(unsigned i=0;i<labels.size();++i){
        int y=154+122*i;
        rect(32,y,1216,108,i==selected?accent:card);
        rect(36,y+4,1208,100,card);
        text(56,y+10,labels[i],i==selected?accent:fg,28,bold);
        if(i<values.size())text(56,y+56,values[i].empty()?"Not entered":values[i],muted,24,nullptr,1220);
    }
    footer(hint);present();
}
static constexpr size_t dropdown_rows=8;
static void dropdown(const std::string& title,const std::vector<std::string>& entries,size_t selected){
    header(title);
    text(40,151,"Select an entry",muted,23);
    text(1000,151,std::to_string(selected+1)+"/"+std::to_string(entries.size()),muted,23);
    const size_t first=(selected/dropdown_rows)*dropdown_rows;
    for(size_t row=0;row<dropdown_rows;++row){
        const size_t index=first+row;if(index>=entries.size())break;
        const int y=192+static_cast<int>(row)*56;
        rect(32,y,1216,52,index==selected?accent:card);
        text(52,y+10,entries[index],fg,23,index==selected?bold:regular,1220);
    }
    footer("D-pad: Move / page   A: Select   B: Back");present();
}
static void status(const std::string& message){
    // Split on codepoint boundaries, retaining the original UTF-8 bytes.
    size_t start=0,pos=0,columns=0;
    while(pos<message.size()){
        size_t before=pos;auto cp=next_codepoint(message,pos);
        if(cp=='\n'||columns==86){
            log.emplace_back(message.substr(start,before-start));
            start=cp=='\n'?pos:before;columns=0;
        }
        if(cp!='\n')++columns;
    }
    if(start<message.size())log.emplace_back(message.substr(start));
    if(log.size()>15)log.erase(log.begin(),log.end()-15);
    header("Results");rect(32,154,1216,490,card);
    int y=169;for(const auto& line:log){
        text(50,y,line,line.rfind("PASS",0)==0?green:line.rfind("FAIL",0)==0?0xff7070:fg,21,mono,1220);
        y+=31;
    }
    footer("Validation progress / report saved locally");present();
}
}
