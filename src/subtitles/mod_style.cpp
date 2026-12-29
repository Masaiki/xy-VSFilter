#include "stdafx.h"
#include <memory>
#include "mod_style.h"
#include "xy_bitmap.h"

#include <algorithm>
#include <list>
#include <set>
#include <Shlwapi.h>
#include <wincodec.h>

#pragma comment(lib, "windowscodecs.lib")

namespace
{
void HashBytes(size_t& hash, const void* data, size_t size)
{
    const BYTE* bytes = static_cast<const BYTE*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= static_cast<size_t>(1099511628211ull);
    }
}

template<class T>
void HashValue(size_t& hash, const T& value)
{
    HashBytes(hash, &value, sizeof(value));
}

// Match numeric equality for all path coordinates, including signed zero.
void HashValue(size_t& hash, double value)
{
    const double normalized = value == 0.0 ? 0.0 : value;
    HashBytes(hash, &normalized, sizeof(normalized));
}

void HashString(size_t& hash, const CStringW& value)
{
    HashBytes(hash, value.GetString(), static_cast<size_t>(value.GetLength()) * sizeof(wchar_t));
}

CStringW NormalizeResourceKey(CStringW value)
{
    value.Trim();
    value.Replace(L'/', L'\\');
    value.MakeLower();
    return value;
}

CStringW GetDirectoryName(CStringW path)
{
    path.Replace(L'/', L'\\');
    const int slash = path.ReverseFind(L'\\');
    return slash >= 0 ? path.Left(slash + 1) : CStringW();
}

CStringW CombinePath(const CStringW& directory, const CStringW& name)
{
    if (directory.IsEmpty() || !PathIsRelativeW(name)) {
        return name;
    }

    CStringW result(directory);
    if (!result.IsEmpty() && result[result.GetLength() - 1] != L'\\') {
        result += L'\\';
    }
    result += name;
    return result;
}

CStringW GetFullPath(const CStringW& path)
{
    if (path.IsEmpty()) {
        return path;
    }

    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetFullPathNameW(path, static_cast<DWORD>(buffer.size()), &buffer[0], NULL);
    if (length == 0 || length >= buffer.size()) {
        return path;
    }
    return CStringW(&buffer[0], static_cast<int>(length));
}

class ComInitialization
{
    bool m_uninitialize;

public:
    ComInitialization()
        : m_uninitialize(false)
    {
        const HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        m_uninitialize = SUCCEEDED(hr);
    }

    ~ComInitialization()
    {
        if (m_uninitialize) {
            CoUninitialize();
        }
    }
};

SharedPtrConstModImageResource DecodeWicImage(IWICImagingFactory* factory,
    IWICBitmapDecoder* decoder, const CStringW& resource_id)
{
    if (!factory || !decoder) {
        return SharedPtrConstModImageResource();
    }

    GUID container_format = GUID_NULL;
    if (FAILED(decoder->GetContainerFormat(&container_format))
            || container_format != GUID_ContainerFormatPng) {
        return SharedPtrConstModImageResource();
    }

    CComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return SharedPtrConstModImageResource();
    }

    UINT width = 0;
    UINT height = 0;
    if (FAILED(frame->GetSize(&width, &height))
            || width == 0 || height == 0
            || width > 16384 || height > 16384) {
        return SharedPtrConstModImageResource();
    }

    const uint64_t byte_count = static_cast<uint64_t>(width) * height * 4;
    if (byte_count > 128ull * 1024 * 1024 || byte_count > UINT_MAX) {
        return SharedPtrConstModImageResource();
    }

    CComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) || !converter
            || FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) {
        return SharedPtrConstModImageResource();
    }

    std::vector<BYTE> pixels(static_cast<size_t>(byte_count));
    const UINT stride = width * 4;
    if (FAILED(converter->CopyPixels(NULL, stride, static_cast<UINT>(byte_count), &pixels[0]))) {
        return SharedPtrConstModImageResource();
    }

    return SharedPtrConstModImageResource(DEBUG_NEW ModImageResource(
        static_cast<int>(width), static_cast<int>(height), &pixels[0], pixels.size(), resource_id));
}

SharedPtrConstModImageResource DecodeWicFile(const CStringW& path)
{
    ComInitialization com;
    CComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) || !factory) {
        return SharedPtrConstModImageResource();
    }

    CComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path, NULL, GENERIC_READ,
            WICDecodeMetadataCacheOnLoad, &decoder))) {
        return SharedPtrConstModImageResource();
    }
    return DecodeWicImage(factory, decoder, path);
}

SharedPtrConstModImageResource DecodeWicMemory(const BYTE* data, size_t byte_count,
    const CStringW& resource_id)
{
    if (!data || byte_count == 0 || byte_count > UINT_MAX) {
        return SharedPtrConstModImageResource();
    }

    ComInitialization com;
    CComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory))) || !factory) {
        return SharedPtrConstModImageResource();
    }

    CComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || !stream
            || FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data),
                static_cast<DWORD>(byte_count)))) {
        return SharedPtrConstModImageResource();
    }

    CComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream, NULL,
            WICDecodeMetadataCacheOnLoad, &decoder))) {
        return SharedPtrConstModImageResource();
    }
    return DecodeWicImage(factory, decoder, resource_id);
}

BYTE CombineOpacity(int first, int second)
{
    return static_cast<BYTE>((first * second + 127) / 255);
}

int WrapCoordinate(int value, int size)
{
    if (size <= 0) {
        return 0;
    }
    value %= size;
    return value < 0 ? value + size : value;
}

DWORD ReverseColor(DWORD color)
{
    return ((color & 0x0000ff) << 16)
        | (color & 0x00ff00)
        | ((color & 0xff0000) >> 16);
}

BYTE InterpolateByte(double top_left, double top_right, double bottom_left, double bottom_right,
    double x, double y_from_bottom)
{
    // Interpolate differences so equal endpoints stay exact. Truncate only once.
    const double top = top_left + (top_right - top_left) * x;
    const double bottom = bottom_left + (bottom_right - bottom_left) * x;
    return static_cast<BYTE>(bottom + (top - bottom) * y_from_bottom);
}

bool SameImage(const SharedPtrConstModImageResource& lhs,
    const SharedPtrConstModImageResource& rhs)
{
    if (lhs.get() == rhs.get()) {
        return true;
    }
    return lhs && rhs
        && lhs->GetWidth() == rhs->GetWidth()
        && lhs->GetHeight() == rhs->GetHeight()
        && lhs->GetHash() == rhs->GetHash()
        && lhs->GetResourceId() == rhs->GetResourceId();
}
}

ModImageResource::ModImageResource(int width, int height, const BYTE* rgba,
    size_t byte_count, const CStringW& resource_id)
    : m_width(width)
    , m_height(height)
    , m_pixels(rgba, rgba + byte_count)
    , m_hash(static_cast<size_t>(1469598103934665603ull))
    , m_resource_id(resource_id)
{
    HashValue(m_hash, m_width);
    HashValue(m_hash, m_height);
    if (!m_pixels.empty()) {
        HashBytes(m_hash, &m_pixels[0], m_pixels.size());
        // Classify once so outlines and shadows use the effective fill.
        for (size_t i = 3; i < m_pixels.size() && (m_opaque || m_transparent); i += 4) {
            m_opaque &= m_pixels[i] == 255;
            m_transparent &= m_pixels[i] == 0;
        }
    }
}

struct ModImageCache::Impl
{
    struct Embedded
    {
        CStringW id;
        CStringW key;
        std::vector<BYTE> data;
    };

    struct Decoded
    {
        CStringW key;
        SharedPtrConstModImageResource image;
        size_t byte_count;
    };

    std::list<Embedded> embedded;
    std::list<Decoded> decoded;
    size_t decoded_bytes;

    Impl()
        : decoded_bytes(0)
    {
    }

    void Trim()
    {
        while (!decoded.empty()
                && (decoded.size() > 64 || decoded_bytes > 128u * 1024 * 1024)) {
            decoded_bytes -= decoded.back().byte_count;
            decoded.pop_back();
        }
    }
};

ModImageCache::ModImageCache()
    : m_impl(NULL)
{
}

ModImageCache::ModImageCache(const ModImageCache& rhs)
    : m_impl(rhs.m_impl ? DEBUG_NEW Impl(*rhs.m_impl) : NULL)
{
}

ModImageCache::~ModImageCache()
{
    delete m_impl;
}

ModImageCache& ModImageCache::operator=(const ModImageCache& rhs)
{
    if (this != &rhs) {
        Impl* replacement = rhs.m_impl ? DEBUG_NEW Impl(*rhs.m_impl) : NULL;
        delete m_impl;
        m_impl = replacement;
    }
    return *this;
}

void ModImageCache::RegisterEmbedded(const CStringW& resource_id, const BYTE* data,
    size_t byte_count)
{
    if (!data || byte_count == 0) {
        return;
    }
    if (!m_impl) {
        m_impl = DEBUG_NEW Impl();
        if (!m_impl) {
            return;
        }
    }

    const CStringW key = NormalizeResourceKey(resource_id);
    for (auto it = m_impl->embedded.begin(); it != m_impl->embedded.end(); ++it) {
        if (it->key == key) {
            it->id = resource_id;
            it->data.assign(data, data + byte_count);
            ResetDecoded();
            return;
        }
    }

    Impl::Embedded embedded;
    embedded.id = resource_id;
    embedded.key = key;
    embedded.data.assign(data, data + byte_count);
    m_impl->embedded.push_back(embedded);
}

SharedPtrConstModImageResource ModImageCache::Resolve(const CStringW& resource_id,
    const CStringW& subtitle_path, const CStringW& resource_path)
{
    if (!m_impl) {
        m_impl = DEBUG_NEW Impl();
        if (!m_impl) {
            return SharedPtrConstModImageResource();
        }
    }

    const CStringW subtitle_directory = GetDirectoryName(subtitle_path);
    CStringW request_key = NormalizeResourceKey(resource_id);
    request_key += L"|";
    request_key += NormalizeResourceKey(subtitle_directory);
    request_key += L"|";
    request_key += NormalizeResourceKey(resource_path);

    for (auto it = m_impl->decoded.begin(); it != m_impl->decoded.end(); ++it) {
        if (it->key == request_key) {
            SharedPtrConstModImageResource result = it->image;
            m_impl->decoded.splice(m_impl->decoded.begin(), m_impl->decoded, it);
            return result;
        }
    }

    SharedPtrConstModImageResource image;
    const CStringW embedded_key = NormalizeResourceKey(resource_id);
    for (const auto& embedded : m_impl->embedded) {
        if (embedded.key == embedded_key) {
            image = DecodeWicMemory(&embedded.data[0], embedded.data.size(), embedded.id);
            break;
        }
    }

    if (!image) {
        std::vector<CStringW> candidates;
        candidates.push_back(resource_id);
        if (!resource_path.IsEmpty()) {
            candidates.push_back(CombinePath(resource_path, resource_id));
        }
        if (!subtitle_directory.IsEmpty()) {
            candidates.push_back(CombinePath(subtitle_directory, resource_id));
        }

        std::set<std::wstring> tried;
        for (const CStringW& candidate : candidates) {
            CStringW full_path = GetFullPath(candidate);
            CStringW normalized = NormalizeResourceKey(full_path);
            if (!tried.insert(std::wstring(normalized.GetString(),
                    normalized.GetLength())).second) {
                continue;
            }
            image = DecodeWicFile(full_path);
            if (image) {
                break;
            }
        }
    }

    Impl::Decoded decoded;
    decoded.key = request_key;
    decoded.image = image;
    decoded.byte_count = image ? image->GetByteCount() : 0;
    m_impl->decoded.push_front(decoded);
    m_impl->decoded_bytes += decoded.byte_count;
    m_impl->Trim();
    return image;
}

void ModImageCache::ResetDecoded()
{
    if (!m_impl) {
        return;
    }
    m_impl->decoded.clear();
    m_impl->decoded_bytes = 0;
}

void ModImageCache::Clear()
{
    delete m_impl;
    m_impl = NULL;
}

ModPaintLayerState::ModPaintLayerState()
    : mode(MOD_PAINT_SOLID)
    , image_x_offset(0)
    , image_y_offset(0)
{
    ZeroMemory(colors, sizeof(colors));
    ZeroMemory(alpha, sizeof(alpha));
}

void ModPaintLayerState::BeginGradient(DWORD color, BYTE transparency)
{
    if (mode == MOD_PAINT_GRADIENT) return;
    mode = MOD_PAINT_GRADIENT;
    image.reset();
    image_id.Empty();
    for (int i = 0; i < 4; ++i) {
        colors[i] = color;
        alpha[i] = transparency;
    }
}

bool ModPaintLayerState::HasUniformAlpha(BYTE solid_alpha, BYTE expected) const
{
    if (mode == MOD_PAINT_IMAGE && image) {
        if (solid_alpha == 255 || image->IsTransparent()) return expected == 255;
        return image->IsOpaque() && solid_alpha == expected;
    }
    if (mode != MOD_PAINT_GRADIENT) return solid_alpha == expected;
    return alpha[0] == expected && alpha[1] == expected
        && alpha[2] == expected && alpha[3] == expected;
}

bool ModPaintLayerState::operator==(const ModPaintLayerState& rhs) const
{
    return mode == rhs.mode
        && memcmp(colors, rhs.colors, sizeof(colors)) == 0
        && memcmp(alpha, rhs.alpha, sizeof(alpha)) == 0
        && image.get() == rhs.image.get()
        && image_id == rhs.image_id
        && image_x_offset == rhs.image_x_offset
        && image_y_offset == rhs.image_y_offset;
}

ModJitterState::ModJitterState()
    : left(0)
    , right(0)
    , up(0)
    , down(0)
    , period_100ns(1)
    , seed(0)
{
}

bool ModJitterState::operator==(const ModJitterState& rhs) const
{
    return left == rhs.left
        && right == rhs.right
        && up == rhs.up
        && down == rhs.down
        && period_100ns == rhs.period_100ns
        && seed == rhs.seed;
}

REFERENCE_TIME ModJitterState::Period() const
{
    // The frame cache and the random sequence must use the same tick boundary.
    return period_100ns >= 1 && period_100ns < static_cast<double>(LLONG_MAX)
        ? static_cast<REFERENCE_TIME>(round(period_100ns)) : 1;
}

CPoint ModJitterState::GetOffset(REFERENCE_TIME rt) const
{
    const uint32_t frame_seed = static_cast<uint32_t>(seed + rt / Period()) * 100u;
    ModRandomGenerator random(frame_seed);
    auto offset = [&](double before, double after) {
        const int low = static_cast<int>(before);
        const int high = static_cast<int>(after);
        return low + high > 0 ? random.Next() % (low + high) - low : 0;
    };
    const int x = offset(left, right);
    const int y = offset(up, down);
    return CPoint(x, y);
}

bool ModStyleState::operator==(const ModStyleState& rhs) const
{
    return feature_mask == rhs.feature_mask
        && vertical_spacing == rhs.vertical_spacing
        && SamePath(rhs)
        && jitter == rhs.jitter
        && paint[0] == rhs.paint[0]
        && paint[1] == rhs.paint[1]
        && paint[2] == rhs.paint[2]
        && paint[3] == rhs.paint[3];
}

uint32_t ModTransformState::PathFeatures() const
{
    return feature_mask & (MOD_FEATURE_Z | MOD_FEATURE_RANDOM |
                           MOD_FEATURE_SYMBOL_ROTATION | MOD_FEATURE_DISTORT);
}

bool ModTransformState::SamePath(const ModTransformState& rhs) const
{
    return PathFeatures() == rhs.PathFeatures()
        && z == rhs.z
        && random_x == rhs.random_x
        && random_y == rhs.random_y
        && random_z == rhs.random_z
        && random_seed == rhs.random_seed
        && font_orientation == rhs.font_orientation
        && distort_x == rhs.distort_x
        && distort_y == rhs.distort_y;
}

void ModTransformState::RecomputePathHash()
{
    size_t path_value = static_cast<size_t>(1469598103934665603ull);
    HashValue(path_value, PathFeatures());
    HashValue(path_value, z);
    HashValue(path_value, random_x);
    HashValue(path_value, random_y);
    HashValue(path_value, random_z);
    HashValue(path_value, random_seed);
    HashValue(path_value, font_orientation);
    for (double x : distort_x) HashValue(path_value, x);
    for (double y : distort_y) HashValue(path_value, y);
    path_hash = path_value;
}

ModStyleState& EnsureWritableModStyleState(SharedPtrModStyleState& state)
{
    if (!state) {
        state.reset(DEBUG_NEW ModStyleState());
    } else if (state.use_count() != 1) {
        state.reset(DEBUG_NEW ModStyleState(*state));
    }
    return *state;
}

// GDI measures and draws in tenths of a degree. Reduce full turns only
// after interpolation and truncation so the animated endpoints stay intact.
static int GdiOrientation(double degrees)
{
    if (!(fabs(degrees) <= INT_MAX / 10.0)) return 0;
    const int tenths = static_cast<int>(degrees * 10) % 3600;
    if (tenths > 1800) return tenths - 3600;
    if (tenths <= -1800) return tenths + 3600;
    return tenths;
}

SharedPtrConstModStyleState FreezeModStyleState(SharedPtrModStyleState state)
{
    if (!state) return {};

    // Words share a path and a gradient when their sampled values agree.
    // Keep fractional overrides in the parser for subsequent transforms.
    auto& word = EnsureWritableModStyleState(state);
    word.font_orientation = GdiOrientation(word.font_orientation) / 10.0;
    if (word.font_orientation != 0) word.feature_mask |= MOD_FEATURE_SYMBOL_ROTATION;
    else word.feature_mask &= ~MOD_FEATURE_SYMBOL_ROTATION;
    if (word.feature_mask & MOD_FEATURE_RANDOM) {
        auto amplitude = [](double v) { return v > 0 && v < INT_MAX / 200 + 1 ? trunc(v) : 0; };
        word.random_x = amplitude(word.random_x);
        word.random_y = amplitude(word.random_y);
        word.random_z = amplitude(word.random_z);
        if (!word.random_x && !word.random_y && !word.random_z)
            word.feature_mask &= ~MOD_FEATURE_RANDOM;
    }
    if (word.feature_mask & MOD_FEATURE_VERTICAL_SPACING) {
        word.vertical_spacing = trunc(word.vertical_spacing);
        if (!word.vertical_spacing) word.feature_mask &= ~MOD_FEATURE_VERTICAL_SPACING;
    }
    if (word.feature_mask & MOD_FEATURE_JITTER) {
        auto distance = [](double v) { return v >= 0 && v <= INT_MAX / 2 ? trunc(v) : 0; };
        auto& jitter = word.jitter;
        jitter.left = distance(jitter.left);
        jitter.right = distance(jitter.right);
        jitter.up = distance(jitter.up);
        jitter.down = distance(jitter.down);
        jitter.period_100ns = static_cast<double>(jitter.Period());
    }
    for (auto& paint : word.paint) {
        if (paint.mode != MOD_PAINT_IMAGE || !paint.image) continue;
        paint.image_x_offset = trunc(fmod(paint.image_x_offset, paint.image->GetWidth()));
        paint.image_y_offset = trunc(fmod(paint.image_y_offset, paint.image->GetHeight()));
    }
    // A default override must join adjacent text just like an absent MOD style.
    // Paint and the random seed can still differ with an empty feature mask.
    static const ModStyleState plain;
    if (word == plain) return {};

    word.RecomputePathHash();
    return state;
}

ModPaintSource::Layer::Layer()
    : mode(MOD_PAINT_SOLID)
    , solid_color(0)
    , gradient_fade_alpha(0xff)
    , image_opacity(0xff)
    , image_x_offset(0)
    , image_y_offset(0)
{
    ZeroMemory(colors, sizeof(colors));
    ZeroMemory(gradient_alpha, sizeof(gradient_alpha));
}

bool ModPaintSource::Layer::operator==(const Layer& rhs) const
{
    return mode == rhs.mode
        && solid_color == rhs.solid_color
        && memcmp(colors, rhs.colors, sizeof(colors)) == 0
        && memcmp(gradient_alpha, rhs.gradient_alpha, sizeof(gradient_alpha)) == 0
        && gradient_fade_alpha == rhs.gradient_fade_alpha
        && SameImage(image, rhs.image)
        && image_opacity == rhs.image_opacity
        && image_x_offset == rhs.image_x_offset
        && image_y_offset == rhs.image_y_offset;
}

ModPaintSource::ModPaintSource()
    : m_layer_count(0)
    , m_hash(static_cast<size_t>(1469598103934665603ull))
{
}

bool ModPaintSource::operator==(const ModPaintSource& rhs) const
{
    if (this == &rhs) {
        return true;
    }
    if (m_hash != rhs.m_hash || m_layer_count != rhs.m_layer_count || !(m_color == rhs.m_color)) {
        return false;
    }
    for (int i = 0; i < m_layer_count; ++i) {
        if (!(m_layers[i] == rhs.m_layers[i])) {
            return false;
        }
    }
    return true;
}

DWORD ModPaintSource::GetColor(int layer, int x, int y_from_bottom, int width, int height,
    int subpixel_x, int subpixel_y, int image_y_from_bottom) const
{
    if (m_layer_count <= 0) {
        return 0;
    }
    layer = max(0, min(layer, m_layer_count - 1));
    const Layer& paint = m_layers[layer];

    if (paint.mode == MOD_PAINT_GRADIENT && width > 0 && height > 0) {
        const double gradient_x = static_cast<double>(x) / width;
        const double gradient_y = static_cast<double>(y_from_bottom) / height;
        DWORD color = 0;
        for (int channel = 0; channel < 3; ++channel) {
            const int shift = channel * 8;
            const BYTE value = InterpolateByte(
                static_cast<BYTE>(paint.colors[0] >> shift),
                static_cast<BYTE>(paint.colors[1] >> shift),
                static_cast<BYTE>(paint.colors[2] >> shift),
                static_cast<BYTE>(paint.colors[3] >> shift),
                gradient_x, gradient_y);
            color |= static_cast<DWORD>(value) << shift;
        }
        const auto& a = paint.gradient_alpha;
        const BYTE alpha = a[0] == a[1] && a[0] == a[2] && a[0] == a[3]
            ? a[0] : InterpolateByte(a[0], a[1], a[2], a[3], gradient_x, gradient_y);
        const BYTE opacity = CombineOpacity(255 - alpha, 255 - paint.gradient_fade_alpha);
        color |= static_cast<DWORD>(opacity) << 24;
        return color;
    }

    if (paint.mode == MOD_PAINT_IMAGE && paint.image) {
        const int image_width = paint.image->GetWidth();
        const int image_height = paint.image->GetHeight();
        if (image_width <= 0 || image_height <= 0) {
            return paint.solid_color;
        }

        const int image_x = WrapCoordinate(x + paint.image_x_offset, image_width);
        const int image_y = WrapCoordinate(
            image_y_from_bottom + paint.image_y_offset, image_height);
        const int previous_x = image_x > 0 ? image_x - 1 : image_x;
        const int next_y = image_y < image_height - 1 ? image_y + 1 : image_y;
        const BYTE* pixels = paint.image->GetPixels();

        auto pixel = [pixels, image_width, image_height](int px, int py, int channel) -> BYTE {
            const int top_down_y = image_height - 1 - py;
            return pixels[(static_cast<size_t>(top_down_y) * image_width + px) * 4 + channel];
        };

        BYTE rgba[4];
        for (int channel = 0; channel < 4; ++channel) {
            const int current = pixel(image_x, image_y, channel);
            const int left = pixel(previous_x, image_y, channel);
            const int upper = pixel(image_x, next_y, channel);
            const int upper_left = pixel(previous_x, next_y, channel);

            // At the boundary the clamped neighbour is the current pixel.
            const int upper_row = (upper * (8 - subpixel_x) + upper_left * subpixel_x) >> 3;
            const int current_row = (current * (8 - subpixel_x) + left * subpixel_x) >> 3;
            rgba[channel] = static_cast<BYTE>((current_row * (8 - subpixel_y)
                + upper_row * subpixel_y) >> 3);
        }

        const BYTE opacity = CombineOpacity(rgba[3], paint.image_opacity);
        const DWORD argb = (static_cast<DWORD>(opacity) << 24)
            | (static_cast<DWORD>(rgba[0]) << 16)
            | (static_cast<DWORD>(rgba[1]) << 8)
            | rgba[2];
        return m_color.TransColor(argb);
    }

    return paint.solid_color;
}

bool HasVariableModPaint(const ModStyleState& state, int first_layer, int second_layer)
{
    const int layers[2] = {first_layer, second_layer};
    for (int i = 0; i < 2; ++i) {
        if (layers[i] < 0 || layers[i] >= 4) {
            continue;
        }
        const ModPaintLayerState& paint = state.paint[layers[i]];
        if (paint.mode == MOD_PAINT_GRADIENT
                || (paint.mode == MOD_PAINT_IMAGE && paint.image)) {
            return true;
        }
    }
    return false;
}

SharedPtrConstModPaintSource CreateModPaintSource(const ModStyleState& state,
    int first_layer, int second_layer, const DWORD* solid_colors, int fade_alpha,
    const XySubRenderFrameConfig& config)
{
    if (!solid_colors || !HasVariableModPaint(state, first_layer, second_layer)) {
        return SharedPtrConstModPaintSource();
    }

    std::shared_ptr<ModPaintSource> result(DEBUG_NEW ModPaintSource());
    result->m_color = config.color;
    const int source_layers[2] = {first_layer, second_layer};
    result->m_layer_count = second_layer >= 0 ? 2 : 1;
    HashValue(result->m_hash, result->m_layer_count);
    HashValue(result->m_hash, result->m_color.Hash());
    for (int source_index = 0; source_index < result->m_layer_count; ++source_index) {
        const int style_index = source_layers[source_index];
        ModPaintSource::Layer& output = result->m_layers[source_index];
        const ModPaintLayerState& input = state.paint[style_index];
        output.solid_color = solid_colors[source_index];
        output.mode = input.mode;

        if (input.mode == MOD_PAINT_GRADIENT) {
            for (int corner = 0; corner < 4; ++corner) {
                const DWORD argb = ReverseColor(input.colors[corner]);
                output.colors[corner] = config.TransColor(argb);
                output.gradient_alpha[corner] = input.alpha[corner];
            }
            output.gradient_fade_alpha = static_cast<BYTE>(fade_alpha);
        } else if (input.mode == MOD_PAINT_IMAGE && input.image) {
            output.image = input.image;
            output.image_opacity = static_cast<BYTE>(solid_colors[source_index] >> 24);
            output.image_x_offset = static_cast<int>(input.image_x_offset);
            output.image_y_offset = static_cast<int>(input.image_y_offset);
        } else {
            output.mode = MOD_PAINT_SOLID;
        }

        HashValue(result->m_hash, output.mode);
        HashValue(result->m_hash, output.solid_color);
        HashBytes(result->m_hash, output.colors, sizeof(output.colors));
        HashBytes(result->m_hash, output.gradient_alpha, sizeof(output.gradient_alpha));
        HashValue(result->m_hash, output.gradient_fade_alpha);
        HashValue(result->m_hash, output.image_opacity);
        HashValue(result->m_hash, output.image_x_offset);
        HashValue(result->m_hash, output.image_y_offset);
        if (output.image) {
            HashValue(result->m_hash, output.image->GetHash());
            HashValue(result->m_hash, output.image->GetWidth());
            HashValue(result->m_hash, output.image->GetHeight());
            HashString(result->m_hash, output.image->GetResourceId());
        }
    }
    return result;
}

ModRandomGenerator::ModRandomGenerator(uint32_t seed)
    : m_state(seed)
{
}

int ModRandomGenerator::Next()
{
    m_state = m_state * 214013u + 2531011u;
    return static_cast<int>((m_state >> 16) & 0x7fffu);
}
