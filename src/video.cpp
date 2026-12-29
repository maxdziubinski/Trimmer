#include "video.h"
#include <d3d10.h>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
#include "video_ps.h"
#include "video_vs.h"

VideoRenderer::~VideoRenderer() {
    if (ctx_) ctx_->ClearState(), ctx_->Flush();  // let the driver free memory now, not later
    av_buffer_unref(&hw_);
    sws_freeContext(sws_);
}

bool VideoRenderer::init(HWND hwnd) {
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = E_FAIL;
    bool hardware = true;
    // Without video support (some virtual machines) decode in software; without
    // any GPU at all, let Windows' software rasteriser draw.
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                           levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &dev_, nullptr, &ctx_);
    if (FAILED(hr)) {
        hardware = false;
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels),
                               D3D11_SDK_VERSION, &dev_, nullptr, &ctx_);
    }
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels),
                               D3D11_SDK_VERSION, &dev_, nullptr, &ctx_);
    if (FAILED(hr)) return false;
    P<ID3D10Multithread> mt;
    if (SUCCEEDED(ctx_.As(&mt)) || SUCCEEDED(dev_.As(&mt))) mt->SetMultithreadProtected(TRUE);

    P<IDXGIDevice1> dxdev;
    P<IDXGIAdapter> ad;
    P<IDXGIFactory2> fac;
    if (FAILED(dev_.As(&dxdev)) || FAILED(dxdev->GetAdapter(&ad)) || FAILED(ad->GetParent(IID_PPV_ARGS(&fac)))) return false;
    dxdev->SetMaximumFrameLatency(1);
    DXGI_SWAP_CHAIN_DESC1 d = {};
    d.Width = d.Height = 16;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.Scaling = DXGI_SCALING_NONE;
    if (FAILED(fac->CreateSwapChainForHwnd(dev_.Get(), hwnd, &d, nullptr, nullptr, &chain_))) return false;
    fac->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    bbW_ = bbH_ = 16;

    if (FAILED(dev_->CreateVertexShader(g_vs, sizeof g_vs, nullptr, &vs_))) return false;
    if (FAILED(dev_->CreatePixelShader(g_ps, sizeof g_ps, nullptr, &ps_))) return false;
    CD3D11_BUFFER_DESC bd(sizeof(Const), D3D11_BIND_CONSTANT_BUFFER);
    if (FAILED(dev_->CreateBuffer(&bd, nullptr, &cb_))) return false;
    CD3D11_SAMPLER_DESC sd(D3D11_DEFAULT);
    if (FAILED(dev_->CreateSamplerState(&sd, &smp_))) return false;

    if (hardware) {
        hw_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        if (hw_) {
            auto h = (AVD3D11VADeviceContext*)((AVHWDeviceContext*)hw_->data)->hwctx;
            h->device = dev_.Get();
            h->device->AddRef();
            if (av_hwdevice_ctx_init(hw_) < 0) av_buffer_unref(&hw_);
        }
    }
    return true;
}

bool VideoRenderer::makeTexture(int w, int h, bool deep) {
    w = (w + 1) & ~1, h = (h + 1) & ~1;
    if (tex_ && w == texW_ && h == texH_ && deep == deep_) return true;
    tex_.Reset(), srvY_.Reset(), srvC_.Reset();
    CD3D11_TEXTURE2D_DESC d(deep ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, w, h, 1, 1, D3D11_BIND_SHADER_RESOURCE);
    if (FAILED(dev_->CreateTexture2D(&d, nullptr, &tex_))) return false;
    CD3D11_SHADER_RESOURCE_VIEW_DESC y(D3D11_SRV_DIMENSION_TEXTURE2D, deep ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM, 0, 1);
    CD3D11_SHADER_RESOURCE_VIEW_DESC c(D3D11_SRV_DIMENSION_TEXTURE2D, deep ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM, 0, 1);
    if (FAILED(dev_->CreateShaderResourceView(tex_.Get(), &y, &srvY_)) || FAILED(dev_->CreateShaderResourceView(tex_.Get(), &c, &srvC_))) {
        tex_.Reset();
        return false;
    }
    texW_ = w, texH_ = h, deep_ = deep;
    return true;
}

bool VideoRenderer::upload(const AVFrame* f) {
    AVColorSpace space = f->colorspace;
    bool full = f->color_range == AVCOL_RANGE_JPEG;
    bool deep;
    if (f->format == AV_PIX_FMT_D3D11) {
        auto src = (ID3D11Texture2D*)f->data[0];
        D3D11_TEXTURE2D_DESC sd;
        src->GetDesc(&sd);
        deep = sd.Format == DXGI_FORMAT_P010;
        if (!makeTexture(f->width, f->height, deep)) return false;
        D3D11_BOX box = {0, 0, 0, std::min<UINT>(texW_, sd.Width), std::min<UINT>(texH_, sd.Height), 1};
        ctx_->CopySubresourceRegion(tex_.Get(), 0, 0, 0, 0, src, (UINT)(intptr_t)f->data[1], &box);
    } else {
        auto desc = av_pix_fmt_desc_get((AVPixelFormat)f->format);
        if (!desc) return false;
        deep = desc->comp[0].depth > 8;
        if (!makeTexture(f->width, f->height, deep) && !(deep && makeTexture(f->width, f->height, deep = false))) return false;
        AVPixelFormat to = deep ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
        if (desc->flags & AV_PIX_FMT_FLAG_RGB) space = AVCOL_SPC_SMPTE170M, full = false;
        switch (f->format) {  // swscale converts these legacy full-range formats itself
            case AV_PIX_FMT_YUVJ420P: case AV_PIX_FMT_YUVJ422P: case AV_PIX_FMT_YUVJ444P: case AV_PIX_FMT_YUVJ440P: full = false;
        }
        sws_ = sws_getCachedContext(sws_, f->width, f->height, (AVPixelFormat)f->format, texW_, texH_, to, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_) return false;
        int pitch = (texW_ * (deep ? 2 : 1) + 63) & ~63;
        buf_.resize((size_t)pitch * texH_ * 3 / 2 + 64);
        uint8_t* dst[4] = {buf_.data(), buf_.data() + (size_t)pitch * texH_};
        int ls[4] = {pitch, pitch};
        sws_scale(sws_, f->data, f->linesize, 0, f->height, dst, ls);
        ctx_->UpdateSubresource(tex_.Get(), 0, nullptr, buf_.data(), pitch, 0);
    }
    visW_ = f->width, visH_ = f->height;

    if (space == AVCOL_SPC_UNSPECIFIED || space == AVCOL_SPC_RGB) space = f->height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    float kr = 0.2126f, kb = 0.0722f;
    if (space == AVCOL_SPC_SMPTE170M || space == AVCOL_SPC_BT470BG || space == AVCOL_SPC_FCC) kr = 0.299f, kb = 0.114f;
    if (space == AVCOL_SPC_BT2020_NCL || space == AVCOL_SPC_BT2020_CL) kr = 0.2627f, kb = 0.0593f;
    float kg = 1 - kr - kb;
    // P010 keeps its 10 bits at the top of 16, hence the slightly different scale.
    float unit = 1.f;
    float yo = full ? 0 : 16 / 255.f, ys = full ? 1 : 255 / 219.f, cs = full ? 1 : 255 / 224.f;
    if (deep) {
        unit = 65535.f / 65472.f;  // code value / 1023
        yo = full ? 0 : 64 / 1023.f, ys = full ? 1 : 1023 / 876.f, cs = full ? 1 : 1023 / 896.f;
    }
    float co = deep ? 512 / 1023.f : 128 / 255.f;
    float rv = 2 * (1 - kr) * cs, bu = 2 * (1 - kb) * cs, gu = -bu * kb / kg, gv = -rv * kr / kg;
    auto row = [&](float* o, float u, float v) { o[0] = ys * unit, o[1] = u * unit, o[2] = v * unit, o[3] = -ys * yo - (u + v) * co; };
    row(c_.r, 0, rv);
    row(c_.g, gu, gv);
    row(c_.b, bu, 0);
    c_.trc = f->color_trc == AVCOL_TRC_SMPTE2084 ? 1.f : f->color_trc == AVCOL_TRC_ARIB_STD_B67 ? 2.f : 0.f;
    c_.wide = f->color_primaries == AVCOL_PRI_BT2020 ? 1.f : 0.f;
    c_.crop[0] = (float)visW_ / texW_;
    c_.crop[1] = (float)visH_ / texH_;
    return true;
}

void VideoRenderer::draw(int w, int h, COLORREF back) {
    if (!chain_ || w < 1 || h < 1) return;
    if (w != bbW_ || h != bbH_ || !rtv_) {
        rtv_.Reset();
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        ctx_->Flush();
        HRESULT hr = chain_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            lost_ = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET;
            return;
        }
        P<ID3D11Texture2D> bb;
        if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&bb))) || FAILED(dev_->CreateRenderTargetView(bb.Get(), nullptr, &rtv_))) return;
        bbW_ = w, bbH_ = h;
    }
    float bg[4] = {GetRValue(back) / 255.f, GetGValue(back) / 255.f, GetBValue(back) / 255.f, 1};
    ctx_->ClearRenderTargetView(rtv_.Get(), bg);
    if (tex_ && visW_) {
        // Rotating the texture lookup backwards rotates the picture forwards.
        static const float m[4][4] = {{1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}};
        memcpy(c_.rot, m[(rot_ / 90) & 3], sizeof c_.rot);
        ctx_->UpdateSubresource(cb_.Get(), 0, nullptr, &c_, 0, 0);
        double s = std::min((double)w / dw_, (double)h / dh_);
        float vw = (float)std::max(1.0, floor(dw_ * s + .5)), vh = (float)std::max(1.0, floor(dh_ * s + .5));
        CD3D11_VIEWPORT vp(floorf((w - vw) / 2), floorf((h - vh) / 2), vw, vh);
        ctx_->RSSetViewports(1, &vp);
        ctx_->OMSetRenderTargets(1, rtv_.GetAddressOf(), nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx_->VSSetShader(vs_.Get(), nullptr, 0);
        ctx_->PSSetShader(ps_.Get(), nullptr, 0);
        ctx_->VSSetConstantBuffers(0, 1, cb_.GetAddressOf());
        ctx_->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
        ctx_->PSSetSamplers(0, 1, smp_.GetAddressOf());
        ID3D11ShaderResourceView* srv[] = {srvY_.Get(), srvC_.Get()};
        ctx_->PSSetShaderResources(0, 2, srv);
        ctx_->Draw(4, 0);
    }
    HRESULT hr = chain_->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) lost_ = true;
}
