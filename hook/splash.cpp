#include "splash.h"

#include <d3d9.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string_view>
#include <vector>

namespace {

template<class T>
struct Release {
    void operator()(T* value) const { value->Release(); }
};

template<class T>
using Com = std::unique_ptr<T, Release<T>>;

struct Image {
    UINT width, height;
    std::vector<BYTE> pixels;
};

constexpr UINT atlasWidth = 1024, atlasHeight = 512, staticSize = 512;
Image atlas{atlasWidth, atlasHeight, {}}, still{staticSize, staticSize, {}};
LARGE_INTEGER frequency{}, started{};
IDirect3DDevice9* textureDevice = nullptr;
IDirect3DTexture9* texture = nullptr;
bool drewSplash = false;
void* staticRaster = nullptr;

bool decode(IWICImagingFactory* wic, HMODULE module, WORD id, const GUID& format, Image& image)
{
    const auto source = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    const auto loaded = source ? LoadResource(module, source) : nullptr;
    const auto data = loaded ? static_cast<BYTE*>(LockResource(loaded)) : nullptr;
    if (!data)
        return false;
    IWICStream* input = nullptr;
    if (FAILED(wic->CreateStream(&input)))
        return false;
    const Com<IWICStream> stream(input);
    if (FAILED(stream->InitializeFromMemory(data, SizeofResource(module, source))))
        return false;
    IWICBitmapDecoder* reader = nullptr;
    if (FAILED(wic->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnLoad, &reader)))
        return false;
    const Com<IWICBitmapDecoder> decoder(reader);
    IWICBitmapFrameDecode* decoded = nullptr;
    if (FAILED(decoder->GetFrame(0, &decoded)))
        return false;
    const Com<IWICBitmapFrameDecode> frame(decoded);
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)))
        return false;
    if (id == 1 ? width != 1280 || height != 1024 : width != atlasWidth || height != atlasHeight)
        return false;
    IWICBitmapScaler* resize = nullptr;
    if (FAILED(wic->CreateBitmapScaler(&resize)))
        return false;
    const Com<IWICBitmapScaler> scaler(resize);
    if (FAILED(scaler->Initialize(frame.get(), image.width, image.height, WICBitmapInterpolationModeFant)))
        return false;
    IWICFormatConverter* conversion = nullptr;
    if (FAILED(wic->CreateFormatConverter(&conversion)))
        return false;
    const Com<IWICFormatConverter> converter(conversion);
    if (FAILED(converter->Initialize(scaler.get(), format, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)))
        return false;
    std::vector<BYTE> pixels(image.width * image.height * 4);
    if (FAILED(converter->CopyPixels(nullptr, image.width * 4, static_cast<UINT>(pixels.size()), pixels.data())))
        return false;
    image.pixels = std::move(pixels);
    return true;
}

bool page(const void* pointer, size_t size, DWORD access)
{
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(pointer, &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & PAGE_GUARD) || !(info.Protect & access))
        return false;
    const auto offset = reinterpret_cast<uintptr_t>(pointer) - reinterpret_cast<uintptr_t>(info.BaseAddress);
    return size <= info.RegionSize - offset;
}

struct RwTexture {
    void* raster;
    void* dictionary;
    void* next;
    void* previous;
    char name[32];
};

bool isSplash(const RwTexture* sprite)
{
    constexpr auto writable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (!sprite || !page(sprite, sizeof(RwTexture), writable) || !sprite->raster)
        return false;
    const auto* end = static_cast<const char*>(std::memchr(sprite->name, 0, sizeof(sprite->name)));
    if (!end)
        return false;
    const std::string_view name(sprite->name, end - sprite->name);
    return name == "title" || name == "title_pc_US" || name == "title_pc_EU" || name == "eax" ||
           name == "nvidia" || (name.size() == 7 && name.substr(0, 6) == "loadsc" &&
                                name.back() >= '0' && name.back() <= '6');
}

using GameRender = void (__cdecl*)();
const auto gameSplash = reinterpret_cast<GameRender>(splashAddress);
const auto gameBar = reinterpret_cast<GameRender>(loadingBarAddress);

void renderStill()
{
    static auto& sprites = *reinterpret_cast<RwTexture* (*)[7]>(0xbab35c);
    std::array<std::pair<RwTexture*, void*>, 7> originals{};
    size_t count = 0;
    if (staticRaster || !still.pixels.empty()) {
        for (auto* sprite : sprites) {
            if (isSplash(sprite) && std::none_of(originals.begin(), originals.begin() + count,
                                                  [sprite](const auto& entry) { return entry.first == sprite; }))
                originals[count++] = {sprite, sprite->raster};
        }
    }
    if (count && !staticRaster) {
        constexpr DWORD createAddress = 0x7fb230, destroyAddress = 0x7fb020, copyAddress = 0x804290;
        constexpr DWORD executable = PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (page(reinterpret_cast<void*>(createAddress), 16, executable) &&
            page(reinterpret_cast<void*>(destroyAddress), 16, executable) &&
            page(reinterpret_cast<void*>(copyAddress), 16, executable)) {
            struct RwImage {
                int flags, width, height, depth, stride;
                BYTE* pixels;
                void* palette;
            };
            const auto create = reinterpret_cast<void* (__cdecl*)(int, int, int, int)>(createAddress);
            const auto destroy = reinterpret_cast<int (__cdecl*)(void*)>(destroyAddress);
            const auto copy = reinterpret_cast<void* (__cdecl*)(void*, RwImage*)>(copyAddress);
            staticRaster = create(staticSize, staticSize, 32, 0x504);
            RwImage image{0, staticSize, staticSize, 32, staticSize * 4, still.pixels.data(), nullptr};
            if (staticRaster && !copy(staticRaster, &image)) {
                destroy(staticRaster);
                staticRaster = nullptr;
            }
        }
        std::vector<BYTE>().swap(still.pixels);
    }
    if (staticRaster) {
        for (size_t i = 0; i < count; ++i)
            originals[i].first->raster = staticRaster;
    }
    gameSplash();
    if (staticRaster) {
        for (size_t i = 0; i < count; ++i)
            originals[i].first->raster = originals[i].second;
    }
}

bool upload(IDirect3DDevice9* device)
{
    if (textureDevice == device)
        return texture != nullptr;
    if (texture) {
        texture->Release();
        texture = nullptr;
    }
    textureDevice = device;
    if (atlas.pixels.empty())
        return false;
    IDirect3DTexture9* resource = nullptr;
    if (FAILED(device->CreateTexture(atlas.width, atlas.height, 1, 0, D3DFMT_X8R8G8B8,
                                     D3DPOOL_MANAGED, &resource, nullptr)))
        return false;
    Com<IDirect3DTexture9> next(resource);
    D3DLOCKED_RECT area{};
    if (FAILED(next->LockRect(0, &area, nullptr, 0)))
        return false;
    for (UINT y = 0; y < atlas.height; ++y)
        std::memcpy(static_cast<BYTE*>(area.pBits) + y * area.Pitch,
                    atlas.pixels.data() + y * atlas.width * 4, atlas.width * 4);
    if (FAILED(next->UnlockRect(0)))
        return false;
    texture = next.release();
    return true;
}

struct Vertex {
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};

struct Layer {
    float x, y, w, h, u, v;
};

constexpr Layer arc{282, 322, 252, 300, 0, 0};
constexpr Layer m{364, 406, 103, 132, 256, 0};
constexpr Layer p{483, 406, 83, 132, 364, 0};
constexpr Layer wordmark{622, 412, 388, 162, 256, 144};

struct Frame {
    IDirect3DDevice9* device;
    D3DVIEWPORT9 viewport;
    float scale, left, top;

    Vertex point(float x, float y, D3DCOLOR color, float u = 0, float v = 0) const
    {
        return {left + x * scale - 0.5f, top + y * scale - 0.5f, 0, 1, color,
                (u + 0.5f) / atlasWidth, (v + 0.5f) / atlasHeight};
    }

    bool rect(float x, float y, float w, float h, D3DCOLOR color, float u = 0, float v = 0,
              float tw = 0, float th = 0) const
    {
        const Vertex vertices[]{
            point(x, y, color, u, v), point(x + w, y, color, u + tw, v),
            point(x, y + h, color, u, v + th), point(x + w, y + h, color, u + tw, v + th)
        };
        return SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(Vertex)));
    }

    bool layer(const Layer& image, float intensity, float slide = 0) const
    {
        return rect(image.x + slide, image.y, image.w, image.h, shade(intensity),
                    image.u, image.v, image.w - 1, image.h - 1);
    }

    bool sweep(float amount, float opacity) const
    {
        if (amount >= 1)
            return layer(arc, opacity);
        if (amount <= 0)
            return true;
        constexpr int segments = 48;
        constexpr float radians = 3.14159265f / 180;
        std::array<Vertex, segments + 2> vertices{};
        const auto color = shade(opacity);
        const auto vertex = [&](float x, float y) {
            return point(x, y, color, arc.u + x - arc.x, arc.v + y - arc.y);
        };
        vertices[0] = vertex(432, 472);
        const auto count = std::max(1, static_cast<int>(std::ceil(segments * amount)));
        for (int i = 0; i <= count; ++i) {
            const float angle = (43 + 274 * amount * i / count) * radians;
            const float cosine = std::cos(angle), sine = std::sin(angle);
            const float x = cosine > 0 ? 101 : 149;
            const float radius = 1 / std::max(std::abs(cosine) / x, std::abs(sine) / 149);
            vertices[i + 1] = vertex(432 + cosine * radius, 472 + sine * radius);
        }
        return SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, count, vertices.data(), sizeof(Vertex)));
    }

    static D3DCOLOR shade(float intensity)
    {
        const auto level = static_cast<BYTE>(std::clamp(intensity, 0.0f, 1.0f) * 255);
        return D3DCOLOR_XRGB(level, level, level);
    }
};

float ease(float time, float first, float last)
{
    const float t = std::clamp((time - first) / (last - first), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

bool drawAnimation(IDirect3DDevice9* device)
{
    if (!device || !frequency.QuadPart || !upload(device))
        return false;
    Frame frame{device, {}, 0, 0, 0};
    if (FAILED(device->GetViewport(&frame.viewport)) || !frame.viewport.Width || !frame.viewport.Height)
        return false;
    const auto& view = frame.viewport;
    frame.scale = std::min(view.Width / 1280.0f, view.Height / 1024.0f);
    frame.left = view.X + (view.Width - 1280 * frame.scale) / 2;
    frame.top = view.Y + (view.Height - 1024 * frame.scale) / 2;

    LARGE_INTEGER now{};
    if (!QueryPerformanceCounter(&now))
        return false;
    if (!started.QuadPart)
        started = now;
    const auto time = static_cast<float>(static_cast<double>(now.QuadPart - started.QuadPart) / frequency.QuadPart);
    const auto fade = *reinterpret_cast<const BYTE*>(0xbab31f) ?
                      1.0f - *reinterpret_cast<const BYTE*>(0xbab320) / 255.0f : 1.0f;

    IDirect3DStateBlock9* state = nullptr;
    if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)))
        return false;
    const Com<IDirect3DStateBlock9> saved(state);
    struct Restore {
        IDirect3DStateBlock9* state;
        ~Restore() { state->Apply(); }
    } restore{state};
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetTexture(0, nullptr);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);

    if (!frame.rect((view.X - frame.left) / frame.scale, (view.Y - frame.top) / frame.scale,
                    view.Width / frame.scale, view.Height / frame.scale, D3DCOLOR_XRGB(0, 0, 0)))
        return false;

    device->SetTexture(0, texture);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);

    const float background = fade * ease(time, 0, .40f);
    const float glow = (0.56f + 0.15f * std::sin(std::max(0.0f, time - 1.2f) * 1.7f)) * background;
    const float appearM = ease(time, .35f, .83f), appearP = ease(time, .45f, .93f);
    if (!frame.rect(105, 80, 1070, 820, Frame::shade(glow), 0, 312, 255, 191) ||
        !frame.sweep(ease(time, .04f, .74f), fade) ||
        !frame.layer(m, appearM * fade, (1 - appearM) * -22) ||
        !frame.layer(p, appearP * fade, (1 - appearP) * -22) ||
        !frame.layer(wordmark, ease(time, .65f, 1.2f) * fade, (1 - ease(time, .65f, 1.2f)) * 12))
        return false;

    const auto progress = *reinterpret_cast<const float*>(0xbab330);
    if (progress > 0 && progress <= 100) {
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        device->SetTexture(0, nullptr);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        const auto channel = [fade](int color) { return static_cast<BYTE>(color * fade); };
        return frame.rect(444, 969, 392, 3, Frame::shade(fade * .17f)) &&
               frame.rect(444, 969, 392 * (progress / 100.0f), 3,
                          D3DCOLOR_XRGB(channel(242), channel(140), channel(24)));
    }
    return true;
}

}

bool prepareSplash(HMODULE module)
{
    constexpr DWORD data = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY;
    if (!page(reinterpret_cast<void*>(0xc97c28), sizeof(void*), data) ||
        !page(reinterpret_cast<void*>(0xbab31f), 0x59, data))
        return false;
    const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialized))
        return false;
    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;
    IWICImagingFactory* object = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, reinterpret_cast<void**>(&object))))
        return false;
    const Com<IWICImagingFactory> wic(object);
    const bool animation = decode(wic.get(), module, 2, GUID_WICPixelFormat32bppBGRA, atlas) &&
                           QueryPerformanceFrequency(&frequency);
    const bool fallback = decode(wic.get(), module, 1, GUID_WICPixelFormat32bppRGBA, still);
    return animation || fallback;
}

void __cdecl renderSplash()
{
    const auto device = *reinterpret_cast<IDirect3DDevice9**>(0xc97c28);
    drewSplash = drawAnimation(device);
    if (!drewSplash)
        renderStill();
}

void __cdecl renderLoadingBar()
{
    if (!drewSplash)
        gameBar();
}
