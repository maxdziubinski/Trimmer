// Direct3D 11 presentation of decoded frames into a child window. Created only
// when a video is opened and used from the video thread alone.
#pragma once
#include "media.h"
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

class VideoRenderer {
public:
    ~VideoRenderer();
    bool init(HWND hwnd);
    AVBufferRef* hwDevice() { return hw_; }  // null when no hardware decoding is possible
    bool upload(const AVFrame* f);           // copies the picture to the GPU
    void setGeometry(int rotation, int displayW, int displayH) { rot_ = rotation, dw_ = displayW, dh_ = displayH; }
    void draw(int clientW, int clientH, COLORREF back);
    bool lost() const { return lost_; }  // driver reset or update: start over with a new device

private:
    template <class T> using P = Microsoft::WRL::ComPtr<T>;
    bool makeTexture(int w, int h, bool deep);
    P<ID3D11Device> dev_;
    P<ID3D11DeviceContext> ctx_;
    P<IDXGISwapChain1> chain_;
    P<ID3D11RenderTargetView> rtv_;
    P<ID3D11VertexShader> vs_;
    P<ID3D11PixelShader> ps_;
    P<ID3D11Buffer> cb_;
    P<ID3D11SamplerState> smp_;
    P<ID3D11Texture2D> tex_;
    P<ID3D11ShaderResourceView> srvY_, srvC_;
    AVBufferRef* hw_ = nullptr;
    SwsContext* sws_ = nullptr;
    std::vector<uint8_t> buf_;
    int texW_ = 0, texH_ = 0, visW_ = 0, visH_ = 0, bbW_ = 0, bbH_ = 0;
    bool deep_ = false, lost_ = false;
    int rot_ = 0, dw_ = 16, dh_ = 9;
    struct Const {
        float rot[4], crop[2], trc, wide, r[4], g[4], b[4];
    } c_ = {};
};
