#pragma once
#include <string>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include "brand_pixels.hpp"
#include <switch.h>
namespace gui {
static constexpr int W=480,H=272;
static uint32_t pixels[W*H];
static uint32_t bg=0x181b25,card=0x262b39,accent=0x648aff,fg=0xf2f4ff,muted=0xa9b1c6,green=0x53d6a0;
static std::vector<std::string> log;
static bool ready=false;
static Framebuffer fb;
static void init(){
    framebufferCreate(&fb,nwindowGetDefault(),1280,720,PIXEL_FORMAT_RGBA_8888,2);
    framebufferMakeLinear(&fb);
    ready=true;
}
static void shutdown(){
    if(!ready)return;
    framebufferClose(&fb);
    ready=false;
}
static void rect(int x,int y,int w,int h,uint32_t c){
    for(int j=std::max(0,y);j<std::min(H,y+h);++j)
        for(int i=std::max(0,x);i<std::min(W,x+w);++i)pixels[j*W+i]=c;
}
static void text(int x,int y,const std::string& s,uint32_t color=fg,int scale=1){
    for(unsigned char c:s){
        if(c<32||c>126)c='?';
        if(x+8*scale>W)break;
        for(int j=0;j<12;++j)for(int i=0;i<8;++i)
            if(brand_font[c-32][j]&(128>>i))rect(x+i*scale,y+j*scale,scale,scale,color);
        x+=8*scale;
    }
}
static void present(){
    if(!ready)return;
    u32 stride=0;auto *p=(uint32_t*)framebufferBegin(&fb,&stride);
    for(int y=0;y<720;++y)for(int x=0;x<1280;++x){auto c=pixels[(y*H/720)*W+x*W/1280];p[y*(stride/4)+x]=0xff000000|((c&255)<<16)|(c&0xff00)|((c>>16)&255);}
    framebufferEnd(&fb);
}
static void header(const std::string& subtitle){
    rect(0,0,W,H,bg);rect(0,0,W,54,card);
    for(int y=0;y<40;++y)for(int x=0;x<40;++x)pixels[(y+7)*W+x+10]=brand_logo[y*40+x];
    text(60,8,"RomM-On-Demand",fg,2);text(60,34,subtitle,muted);
}
static void footer(const std::string& s){rect(0,250,W,22,card);text(12,255,s,muted);}
static void form(const std::vector<std::string>& labels,const std::vector<std::string>& values,unsigned selected,const std::string& hint){
    header("Engine Validator | Connection setup");
    for(unsigned i=0;i<labels.size();++i){
        int y=60+45*i;rect(12,y,456,40,i==selected?accent:card);rect(15,y+3,450,34,card);
        text(24,y+5,labels[i],i==selected?accent:fg);
        if(i<values.size())text(24,y+20,values[i].empty()?"Not entered":values[i],muted);
    }footer(hint);present();
}

static constexpr size_t dropdown_rows = 8;

static void dropdown(
    const std::string& title,
    const std::vector<std::string>& entries,
    size_t selected
){
    header("Engine Validator | " + title);

    rect(12,59,456,23,card);
    text(20,64,"Select an entry",accent);
    text(300,64,std::to_string(selected+1)+"/"+
         std::to_string(entries.size()),muted);

    const size_t first =
        (selected/dropdown_rows)*dropdown_rows;

    for(size_t row=0; row<dropdown_rows; ++row){
        const size_t index=first+row;
        if(index>=entries.size())break;

        const int y=86+static_cast<int>(row)*18;

        rect(12,y,456,17,index==selected?accent:card);

        auto label=entries[index];

        if(label.size()>54)
            label=label.substr(0,51)+"...";

        text(20,y+2,label,
             index==selected?0xffffff:fg);
    }

    footer("D-pad: Move/Page  A: Select  B: Back");
    present();
}

static void status(const std::string& message){
    for(size_t offset=0;offset<message.size();offset+=55)log.push_back(message.substr(offset,55));
    if(log.size()>12)log.erase(log.begin(),log.end()-12);
    header("Engine Validator | Test results");
    rect(12,62,456,180,card);
    int y=70;for(auto &line:log){text(20,y,line,line.rfind("PASS",0)==0?green:line.rfind("FAIL",0)==0?0xff7070:fg);y+=14;}
    footer("Validation progress / report saved locally");present();
}
}
