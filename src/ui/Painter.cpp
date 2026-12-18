#include "Painter.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstring>

namespace snap {
using Microsoft::WRL::ComPtr;
using namespace D2D1;
namespace {
void check(HRESULT hr) {
    if(FAILED(hr)) throw std::runtime_error("Direct2D");
}
ComPtr<IDWriteTextLayout> layoutFor(const Mark& m) {
    static ComPtr<IDWriteFactory> factory;
    if(!factory)
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf())));
    ComPtr<IDWriteTextFormat> format;
    check(factory->CreateTextFormat(m.style.font.c_str(),nullptr,
        m.style.bold?DWRITE_FONT_WEIGHT_BOLD:DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,float(m.style.fontSize),L"zh-CN",&format));
    check(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
    ComPtr<IDWriteTextLayout> layout;
    check(factory->CreateTextLayout(m.text.data(),UINT32(m.text.size()),format.Get(),
                                    65536.f,65536.f,&layout));
    return layout;
}
bool hasMosaic(const Document& doc,const Mark* draft=nullptr) {
    return (draft && draft->kind==Tool::Mosaic) ||
           std::any_of(doc.items.begin(),doc.items.end(),[](const auto& m){return m->kind==Tool::Mosaic;});
}

uint32_t average(const MosaicSource& source,Rect cell) {
    uint32_t red=0,green=0,blue=0;
    auto sample=[&](Rect area,const uint32_t* data,int pitch) {
        auto part=cell.clip(area);
        if(!part.valid()) return;
        for(int y=part.t;y<part.b;++y) {
            auto row=data+size_t(y-area.t)*pitch+(part.l-area.l);
            for(int x=part.l;x<part.r;++x) {
                auto v=*row++;
                red+=(v>>16)&255; green+=(v>>8)&255; blue+=v&255;
            }
        }
    };
    if(source.image) sample(source.bounds,source.image->pixels.data(),source.image->width);
    else for(const auto& s:*source.screens) sample(s->area,s->pixels(),s->pitch);
    // The extractor fills any gaps in a sparse monitor layout with black.
    auto count=unsigned(cell.w()*cell.h());
    return 0xff000000u|((red/count)<<16)|((green/count)<<8)|(blue/count);
}

void mosaic(ID2D1RenderTarget* target,const Mark& mark,const MosaicSource& source,Rect visible) {
    const auto grid=mark.bounds();
    const auto area=grid.clip(source.bounds);
    const auto part=area.clip(visible);
    if(!part.valid()) return;
    const int step=std::clamp(mark.style.width,2,120);
    const int left=grid.l+((part.l-grid.l)/step)*step;
    const int top=grid.t+((part.t-grid.t)/step)*step;
    // Each texel represents a complete cell, even when it spans two displays
    // or two export tiles. Clip the scaled texture to the mark, never its samples.
    constexpr int limit=512;
    const auto props=BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
    std::vector<uint32_t> cells;
    for(int y=top;y<part.b;y+=step*limit) for(int x=left;x<part.r;x+=step*limit) {
        const int cols=std::min(limit,(part.r-x+step-1)/step);
        const int rows=std::min(limit,(part.b-y+step-1)/step);
        cells.resize(size_t(rows)*cols);
        for(int j=0;j<rows;++j) for(int i=0;i<cols;++i) {
            const int l=x+i*step,t=y+j*step;
            cells[j*cols+i]=average(source,area.clip({l,t,l+step,t+step}));
        }
        ComPtr<ID2D1Bitmap> bitmap;
        check(target->CreateBitmap(SizeU(cols,rows),cells.data(),cols*4,props,&bitmap));
        target->PushAxisAlignedClip(RectF(float(area.l),float(area.t),float(area.r),float(area.b)),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
        target->DrawBitmap(bitmap.Get(),RectF(float(x),float(y),float(x+cols*step),float(y+rows*step)),
                           1.f,D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        target->PopAxisAlignedClip();
    }
}
struct Painter {
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1StrokeStyle> round;
    Painter() {
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()));
        auto props=RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96);
        check(factory->CreateDCRenderTarget(&props,&target));
        check(target->CreateSolidColorBrush(ColorF(0u),&brush));
        auto style=StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND);
        check(factory->CreateStrokeStyle(style,nullptr,0,&round));
    }
    void mark(const Mark& m,const MosaicSource& source,Rect visible) {
        if(!m.valid()) return;
        if(m.kind==Tool::Mosaic) return mosaic(target.Get(),m,source,visible);
        auto a=m.pts.front(), b=m.pts.back();
        auto shape=RectF(float(std::min(a.x,b.x)),float(std::min(a.y,b.y)),
                         float(std::max(a.x,b.x)),float(std::max(a.y,b.y)));
        float w=float(m.style.width);
        auto point=[](Point p){ return Point2F(float(p.x),float(p.y)); };
        auto color=brush.Get();
        color->SetColor(ColorF(m.style.rgb));
        if(m.kind==Tool::Text) {
            auto layout=layoutFor(m);
            if(m.style.background) {
                auto rgb=m.style.rgb;
                bool light=((rgb>>16)*3+((rgb>>8)&255)*6+(rgb&255))>1540;
                color->SetColor(ColorF(light?0x1b263cu:0xffffffu));
                target->FillRectangle(shape,color);
                color->SetColor(ColorF(rgb));
            }
            target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            target->DrawTextLayout(point(a),layout.Get(),color);
        } else if(m.kind==Tool::Box) target->DrawRectangle(shape,color,w);
        else if(m.kind==Tool::Oval) {
            auto center=Point2F((shape.left+shape.right)/2,(shape.top+shape.bottom)/2);
            target->DrawEllipse(Ellipse(center,center.x-shape.left,center.y-shape.top),color,w);
        } else if(m.kind==Tool::Pen) {
            if(m.pts.size()==1) target->FillEllipse(Ellipse(point(a),w/2,w/2),color);
            for(size_t i=1;i<m.pts.size();++i)
                target->DrawLine(point(m.pts[i-1]),point(m.pts[i]),color,w,round.Get());
        } else if(m.kind==Tool::Arrow) {
            float dx=float(b.x-a.x),dy=float(b.y-a.y);
            float length=std::hypot(dx,dy);
            float factor=std::min(.55f,(11+3*w)/length);
            dx*=factor; dy*=factor;
            auto end=Point2F(float(b.x)-dx,float(b.y)-dy);
            target->DrawLine(point(a),Point2F(end.x+dx*.3f,end.y+dy*.3f),color,std::min(w,length*.3f));
            ComPtr<ID2D1PathGeometry> head;
            check(factory->CreatePathGeometry(&head));
            ComPtr<ID2D1GeometrySink> path;
            check(head->Open(&path));
            path->BeginFigure(point(b),D2D1_FIGURE_BEGIN_FILLED);
            path->AddLine(Point2F(end.x+dy*.384f,end.y-dx*.384f));
            path->AddLine(Point2F(end.x-dy*.384f,end.y+dx*.384f));
            path->EndFigure(D2D1_FIGURE_END_CLOSED);
            check(path->Close());
            target->FillGeometry(head.Get(),color);
        }
    }
};
}

void measureText(Mark& mark) {
    auto layout=layoutFor(mark);
    DWRITE_TEXT_METRICS metrics{};
    check(layout->GetMetrics(&metrics));
    mark.pts.resize(2);
    mark.pts.back()=mark.pts.front()+Point{std::max(1,int(std::ceil(metrics.widthIncludingTrailingWhitespace))),
                                         std::max(1,int(std::ceil(metrics.height)))};
}

void paintMarks(HDC dc,Rect clip,Point origin,float zoom,const Document& doc,
                const Mark* draft,int replacing,int selected,MosaicSource source) {
    if(!clip.valid() || (doc.items.empty() && !draft)) return;
    Rect visible{int(std::floor((clip.l-origin.x)/zoom)),int(std::floor((clip.t-origin.y)/zoom)),
                 int(std::ceil((clip.r-origin.x)/zoom)),int(std::ceil((clip.b-origin.y)/zoom))};
    Image snapshot;
    if(!source.image && !source.screens && hasMosaic(doc,draft)) {
        // Standalone DC previews have no immutable image supplied by the editor.
        Surface copy(visible.w(),visible.h());
        if(!StretchBlt(copy.dc,0,0,visible.w(),visible.h(),dc,clip.l,clip.t,clip.w(),clip.h(),SRCCOPY) ||
           !GdiFlush()) throw std::runtime_error("mosaic preview");
        snapshot=Image(visible.w(),visible.h());
        std::copy_n(copy.data,snapshot.pixels.size(),snapshot.pixels.data());
        source={visible,&snapshot};
    }
    static Painter painter;
    auto& ctx=painter.target;
    auto area=native(clip);
    check(ctx->BindDC(dc,&area));
    ctx->BeginDraw();
    ctx->SetTransform(Matrix3x2F::Scale(zoom,zoom)*
        Matrix3x2F::Translation(float(origin.x-clip.l),float(origin.y-clip.t)));
    for(int i=0;i<int(doc.items.size());++i) {
        if(i==replacing && !draft) continue; // native edit control covers this mark
        auto& m=i==replacing && draft?*draft:*doc.items[i];
        painter.mark(m,source,visible);
        if(selected==i) {
            auto r=m.bounds();
            float pad=(4.f/zoom)+(m.kind==Tool::Mosaic || m.kind==Tool::Text?0.f:m.style.width*.5f);
            painter.brush->SetColor(ColorF(0x2463eb));
            ctx->DrawRectangle(RectF(r.l-pad,r.t-pad,r.r+pad,r.b+pad),painter.brush.Get(),1.5f/zoom);
        }
    }
    if(draft && replacing<0) painter.mark(*draft,source,visible);
    check(ctx->EndDraw());
}

void flatten(Image& image,Point imageOrigin,const Document& doc,MosaicSource source) {
    if(doc.items.empty()) return;
    Image original;
    if(((!source.image && !source.screens) || source.image==&image) && hasMosaic(doc)) {
        original=image;
        source={image.bounds().moved(imageOrigin),&original};
    }
    constexpr int tile=2048;
    Surface tmp(std::min(tile,image.width),std::min(tile,image.height));
    for(int y=0;y<image.height;y+=tile) for(int x=0;x<image.width;x+=tile) {
        int w=std::min(tile,image.width-x),h=std::min(tile,image.height-y);
        int pitch=std::min(tile,image.width);
        auto base=image.pixels.data()+size_t(y)*image.width+x;
        for(int i=0;i<h;++i) std::memcpy(tmp.data+i*pitch,base+i*image.width,w*4);
        paintMarks(tmp.dc,{0,0,w,h},Point{-x,-y}-imageOrigin,1.f,doc,nullptr,-1,-1,source);
        GdiFlush();
        for(int i=0;i<h;++i)
            std::transform(tmp.data+i*pitch,tmp.data+i*pitch+w,base+i*image.width,
                [](uint32_t px){ return px|0xff000000u; });
    }
}
}
