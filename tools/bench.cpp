// Recorder benchmark "game": uncapped GPU-heavy D3D11 renderer with a timestamp barcode.
//
//   ar_bench.exe run <seconds> <frametimes.csv> [iters]   borderless fullscreen, uncapped (tearing),
//                                                         writes one frame interval (ms) per line
//   ar_bench.exe ref <out_dir> <t_ms> [<t_ms> ...]         renders the exact frame for each t_ms to
//                                                         <out_dir>\<t_ms>.ppm (quality reference)
//
// Every pixel is a pure function of the integer t_ms shown in the barcode (top-left, 32 bits,
// 48 px blocks, red guard blocks at both ends), so a recorded frame can be compared with a
// pixel-exact reference render.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static const char *kShader = R"(
cbuffer C : register(b0) { float T; float W; float H; uint TMS; uint ITERS; uint3 PAD; };
struct V { float4 p : SV_Position; };
V vs(uint id : SV_VertexID) {
    V o; float2 uv = float2((id << 1) & 2, id & 2);
    o.p = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); return o;
}
float hash(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float vnoise(float2 p) {
    float2 i = floor(p), f = frac(p); f = f * f * (3 - 2 * f);
    return lerp(lerp(hash(i), hash(i + float2(1, 0)), f.x),
                lerp(hash(i + float2(0, 1)), hash(i + float2(1, 1)), f.x), f.y);
}
float4 ps(V v) : SV_Target {
    float2 px = floor(v.p.xy);
    // barcode: blocks 0 and 33 red guards, 1..32 = bits of TMS (MSB first)
    if (px.y < 48 && px.x < 34 * 48) {
        uint b = (uint)(px.x / 48);
        if (b == 0 || b == 33) return float4(1, 0, 0, 1);
        uint bit = (TMS >> (32 - b)) & 1;
        return bit ? float4(1, 1, 1, 1) : float4(0, 0, 0, 1);
    }
    float t = T;
    float2 uv = px / H;
    float a = t * 0.3;
    float2x2 R = float2x2(cos(a), -sin(a), sin(a), cos(a));
    float2 q = mul(R, uv - float2(W / H * 0.5, 0.5)) * 6 + float2(t * 1.7, t * 0.6);
    // GPU load: domain warp iterations (each one changes the result slightly, so it can't be removed)
    for (uint k = 0; k < ITERS; k++) q += 0.002 * sin(q.yx * 1.31 + k * 0.7);
    float n = 0, amp = 0.5; float2 pp = q;
    for (int o = 0; o < 7; o++) { n += amp * vnoise(pp); pp = pp * 2.03 + 1.7; amp *= 0.5; }
    float3 col = 0.5 + 0.5 * cos(6.2831 * (n + float3(0, 0.33, 0.67) + t * 0.1));
    // fine scrolling detail (text-like) in the lower band: worst case for an encoder
    if (px.y > H * 0.7) {
        float c = step(0.5, frac((px.x + t * 240) / 6)) * step(0.5, frac((px.y + floor(t * 3)) / 4));
        col = lerp(col, float3(c, c, c), 0.6);
    }
    // fast moving bright box
    float bx = (0.5 + 0.45 * sin(t * 2.1)) * W, by = (0.45 + 0.2 * cos(t * 3.3)) * H;
    if (abs(px.x - bx) < 90 && abs(px.y - by) < 90) col = float3(1, 0.9, 0.2);
    return float4(col, 1);
}
)";

struct CB { float t, w, h; UINT tms, iters, pad[3]; };

static bool g_quit = false;
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { g_quit = true; return 0; }
    if (m == WM_CLOSE || m == WM_DESTROY) { g_quit = true; PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

struct Gfx {
    ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr; ID3D11Buffer *cb = nullptr;
    bool init(IDXGIAdapter *ad) {
        if (FAILED(D3D11CreateDevice(ad, ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                     nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return false;
        ID3DBlob *b = nullptr, *err = nullptr;
        if (FAILED(D3DCompile(kShader, strlen(kShader), "bench", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &b, &err))) {
            OutputDebugStringA(err ? (char *)err->GetBufferPointer() : "vs"); return false;
        }
        dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs); b->Release();
        if (FAILED(D3DCompile(kShader, strlen(kShader), "bench", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &b, &err))) {
            fprintf(stderr, "%s\n", err ? (char *)err->GetBufferPointer() : "ps"); return false;
        }
        dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps); b->Release();
        D3D11_BUFFER_DESC bd = {sizeof(CB), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
        return SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb));
    }
    void draw(ID3D11RenderTargetView *rtv, int W, int H, UINT tms, UINT iters) {
        CB c = {tms / 1000.0f, (float)W, (float)H, tms, iters, {}};
        ctx->UpdateSubresource(cb, 0, nullptr, &c, 0, 0);
        D3D11_VIEWPORT vp = {0, 0, (float)W, (float)H, 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &cb);
        ctx->Draw(3, 0);
    }
};

static int run(int seconds, const char *csv, UINT iters) {
    int W = GetSystemMetrics(SM_CXSCREEN), H = GetSystemMetrics(SM_CYSCREEN);
    WNDCLASSA wc = {}; wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandle(nullptr);
    wc.lpszClassName = "ARBenchClass"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "AR Bench", WS_POPUP | WS_VISIBLE, 0, 0, W, H,
                                nullptr, nullptr, wc.hInstance, nullptr);
    SetForegroundWindow(hwnd);
    ShowCursor(FALSE);

    Gfx g; if (!g.init(nullptr)) return 3;
    IDXGIDevice *xd = nullptr; IDXGIAdapter *ad = nullptr; IDXGIFactory5 *f = nullptr;
    g.dev->QueryInterface(&xd); xd->GetAdapter(&ad); ad->GetParent(__uuidof(IDXGIFactory5), (void **)&f);
    BOOL tearing = FALSE; f->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing));
    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.Width = W; sd.Height = H; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 3;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    IDXGISwapChain1 *sc = nullptr;
    if (FAILED(f->CreateSwapChainForHwnd(g.dev, hwnd, &sd, nullptr, nullptr, &sc))) return 4;
    ID3D11Texture2D *bb = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb);
    g.dev->CreateRenderTargetView(bb, nullptr, &rtv); bb->Release();

    LARGE_INTEGER fq, t0, prev, now; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t0); prev = t0;
    std::vector<float> ft; ft.reserve(seconds * 1000);
    MSG msg;
    while (!g_quit) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) g_quit = true;
            TranslateMessage(&msg); DispatchMessage(&msg);
        }
        QueryPerformanceCounter(&now);
        UINT tms = (UINT)((now.QuadPart - t0.QuadPart) * 1000 / fq.QuadPart);
        if (tms >= (UINT)seconds * 1000) break;
        g.draw(rtv, W, H, tms, iters);
        if (getenv("AR_BENCH_VSYNC")) sc->Present(1, 0); else sc->Present(0, tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
        QueryPerformanceCounter(&now);
        ft.push_back((float)((now.QuadPart - prev.QuadPart) * 1000.0 / fq.QuadPart));
        prev = now;
    }
    FILE *o = fopen(csv, "w");
    if (o) { for (size_t i = 1; i < ft.size(); i++) fprintf(o, "%.4f\n", ft[i]); fclose(o); }
    return 0;
}

static int ref(const char *dir, int n, char **tms, UINT iters) {
    int W = GetSystemMetrics(SM_CXSCREEN), H = GetSystemMetrics(SM_CYSCREEN);
    Gfx g; if (!g.init(nullptr)) return 3;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *rt = nullptr, *st = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    g.dev->CreateTexture2D(&td, nullptr, &rt); g.dev->CreateRenderTargetView(rt, nullptr, &rtv);
    td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    g.dev->CreateTexture2D(&td, nullptr, &st);
    std::vector<unsigned char> rgb((size_t)W * H * 3);
    for (int i = 0; i < n; i++) {
        UINT t = (UINT)strtoul(tms[i], nullptr, 10);
        g.draw(rtv, W, H, t, iters);
        g.ctx->CopyResource(st, rt);
        D3D11_MAPPED_SUBRESOURCE m; g.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
        for (int y = 0; y < H; y++) {
            const unsigned char *s = (const unsigned char *)m.pData + (size_t)y * m.RowPitch;
            for (int x = 0; x < W; x++) memcpy(&rgb[((size_t)y * W + x) * 3], s + x * 4, 3);
        }
        g.ctx->Unmap(st, 0);
        std::string p = std::string(dir) + "\\" + tms[i] + ".ppm";
        FILE *o = fopen(p.c_str(), "wb"); if (!o) return 5;
        fprintf(o, "P6\n%d %d\n255\n", W, H); fwrite(rgb.data(), 1, rgb.size(), o); fclose(o);
    }
    return 0;
}

int main(int argc, char **argv) {
    SetProcessDPIAware();
    UINT iters = (UINT)atoi(getenv("AR_BENCH_ITERS") ? getenv("AR_BENCH_ITERS") : "48");
    if (argc >= 4 && !strcmp(argv[1], "run")) {
        if (argc >= 5) iters = (UINT)atoi(argv[4]);
        return run(atoi(argv[2]), argv[3], iters);
    }
    if (argc >= 4 && !strcmp(argv[1], "ref")) return ref(argv[2], argc - 3, argv + 3, iters);
    fprintf(stderr, "usage: ar_bench run <sec> <csv> [iters] | ref <dir> <t_ms>...\n");
    return 1;
}
