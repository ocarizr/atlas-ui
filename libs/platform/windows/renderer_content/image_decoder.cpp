/** @file @brief WIC decoding from bounded memory, never paths or file handles. */
#include <Windows.h>
#include <atlas/renderer_content/images.hpp>
#include <limits>
#include <wincodec.h>
#include <wrl/client.h>

namespace atlas::renderer_content
{
namespace
{
/// @brief Balance this job's COM reference even on decoder failure or cancellation.
class apartment
{
  public:
    apartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED))
    {
    } ///< Reuse an existing caller apartment without changing its policy.

    bool ready() const noexcept
    {
        return result_ == RPC_E_CHANGED_MODE || SUCCEEDED(result_);
    } ///< COM must be usable before invoking WIC.

    ~apartment()
    {
        if (SUCCEEDED(result_))
        {
            CoUninitialize();
        }
    } ///< Release only our reference.
  private:
    HRESULT result_; ///< S_FALSE also increments the COM initialization count.
};

/// @brief Convert one validated static frame without retaining the source beyond the call.
decoded_image convert_frame(IWICImagingFactory& factory, IWICBitmapDecoder& decoder,
                            const image_limits& limits,
                            std::shared_ptr<std::pmr::memory_resource> memory,
                            const std::stop_token& stop)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder.GetFrame(0, &frame)))
    {
        return decoded_image::failure(decode_errc::codec);
    }

    UINT width{}, height{};
    if (FAILED(frame->GetSize(&width, &height)))
    {
        return decoded_image::failure(decode_errc::codec);
    }

    if (stop.stop_requested())
    {
        return decoded_image::failure(decode_errc::cancelled);
    }

    ComPtr<IWICFormatConverter> converted;
    if (FAILED(factory.CreateFormatConverter(&converted)))
    {
        return decoded_image::failure(decode_errc::codec);
    }

    if (FAILED(converted->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                                     WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)))
    {
        return decoded_image::failure(decode_errc::codec);
    }

    auto output = prepare_image(width, height, limits, std::move(memory));
    if (auto* error = output.error_if())
    {
        return decoded_image::failure(*error);
    }

    auto image = std::move(*output.value_if());
    const auto size = image->pixels.size();
    if (FAILED(converted->CopyPixels(nullptr, image->width * 4, static_cast<UINT>(size),
                                     reinterpret_cast<BYTE*>(image->pixels.data()))))
    {
        return decoded_image::failure(decode_errc::codec);
    }

    if (stop.stop_requested())
    {
        return decoded_image::failure(decode_errc::cancelled);
    }

    return decoded_image::success(std::move(image));
}

/// @brief Each invocation owns its COM objects; shared decoder instances are reentrant.
class wic_decoder final : public image_decoder
{
  public:
    decoded_image decode(std::span<const std::uint8_t> encoded, const image_limits& limits,
                         std::shared_ptr<std::pmr::memory_resource> memory,
                         std::stop_token stop) const override
    {
        if (!limits.try_validate().has_value())
        {
            return decoded_image::failure(decode_errc::invalid_limits);
        }

        if (stop.stop_requested())
        {
            return decoded_image::failure(decode_errc::cancelled);
        }

        if (encoded.empty() || encoded.size() > std::numeric_limits<DWORD>::max())
        {
            return decoded_image::failure(decode_errc::invalid_input);
        }

        const apartment com;
        if (!com.ready())
        {
            return decoded_image::failure(decode_errc::codec);
        }

        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))))
        {
            return decoded_image::failure(decode_errc::codec);
        }

        // WIC's memory stream API requires mutable storage; never cast away input constness.
        std::vector<std::uint8_t> storage(encoded.begin(), encoded.end());
        ComPtr<IWICStream> stream;
        if (FAILED(factory->CreateStream(&stream)))
        {
            return decoded_image::failure(decode_errc::codec);
        }

        if (FAILED(
                stream->InitializeFromMemory(storage.data(), static_cast<DWORD>(storage.size()))))
        {
            return decoded_image::failure(decode_errc::codec);
        }

        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                    WICDecodeMetadataCacheOnDemand, &decoder)))
        {
            return decoded_image::failure(decode_errc::codec);
        }

        GUID container{};
        if (FAILED(decoder->GetContainerFormat(&container)))
        {
            return decoded_image::failure(decode_errc::codec);
        }

        if (container != GUID_ContainerFormatPng && container != GUID_ContainerFormatBmp &&
            container != GUID_ContainerFormatJpeg)
        {
            return decoded_image::failure(decode_errc::unsupported);
        }

        UINT frames = 0;
        if (FAILED(decoder->GetFrameCount(&frames)))
        {
            return decoded_image::failure(decode_errc::codec);
        }

        if (frames != 1)
        {
            return decoded_image::failure(decode_errc::unsupported);
        }

        return convert_frame(*factory.Get(), *decoder.Get(), limits, std::move(memory), stop);
    } ///< Normalize the first static frame to tight top-down RGBA8 without color management.
};
} // namespace

/// @brief Select the Windows implementation without leaking native objects to callers.
std::shared_ptr<const image_decoder> make_image_decoder()
{
    return std::make_shared<wic_decoder>();
}
} // namespace atlas::renderer_content
