#include "MediaGpu.h"
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>

namespace Mira {
HRESULT (*create_video_device)(IDXGIAdapter *adapter, ID3D11Device **device) = nullptr;

VideoDevice::VideoDevice(IDXGIAdapter *adapter, const LUID &card) : card(card)
{
	if (!create_video_device)
		throw std::runtime_error("no device for decoding");
	CheckMedia(create_video_device(adapter, &device), "creating a device for decoding");
	// The decoders work from threads of their own.
	ComPtr<ID3D10Multithread> threads;
	CheckMedia(device.As(&threads), "protecting the device");
	threads->SetMultithreadProtected(TRUE);
	device->GetImmediateContext(&context);
	CheckMedia(device.As(&video), "finding the video engine");
	CheckMedia(context.As(&video_context), "finding the video engine");
	UINT token = 0;
	CheckMedia(MediaFoundation::Get().create_device_manager(&token, &manager), "sharing the device");
	CheckMedia(manager->ResetDevice(device.Get(), token), "sharing the device");
}

namespace {
std::mutex device_guard, leave_guard;
std::condition_variable relieved;
std::shared_ptr<VideoDevice> kept;
uint32_t leaving = 0;
}

void VideoDevice::Leave(std::shared_ptr<VideoDevice> device)
{
	std::unique_lock lock(leave_guard);
	const uint32_t turn = ++leaving;
	kept.swap(device);
	relieved.notify_all();
	// Only the thread that left last waits, so there is never more than one.
	relieved.wait_for(lock, std::chrono::milliseconds(linger.load()), [&] { return leaving != turn; });
	if (leaving == turn)
		device = std::move(kept);
	lock.unlock();
	device.reset(); // here, where nobody waits for it
}

std::shared_ptr<VideoDevice> VideoDevice::Get(IDXGIAdapter *adapter)
{
	static std::weak_ptr<VideoDevice> last;
	DXGI_ADAPTER_DESC desc{};
	adapter->GetDesc(&desc);
	// Making one takes its time, so whoever comes second waits for the first one's.
	std::lock_guard lock(device_guard);
	auto device = last.lock();
	if (!device || memcmp(&device->card, &desc.AdapterLuid, sizeof(LUID)) || FAILED(device->device->GetDeviceRemovedReason()))
		last = device = std::make_shared<VideoDevice>(adapter, desc.AdapterLuid);
	return device;
}

VideoGpu::VideoGpu(std::shared_ptr<VideoDevice> given) : owner(std::move(given)), device(owner->device.Get()),
	context(owner->context.Get()), video(owner->video.Get()), video_context(owner->video_context.Get())
{
	ComPtr<ID3D11Device5> newer;
	if (FAILED(owner->device.As(&newer)) || FAILED(owner->context.As(&signaller)) ||
		FAILED(newer->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
		const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT};
		CheckMedia(device->CreateQuery(&query, &finished), "creating a query");
	}
}

VideoGpu::~VideoGpu()
{
	inputs.clear();
	for (Place &place : places)
		place = {};
	processor.Reset();
	context->Flush(); // or the card keeps what it was told to forget
}

void VideoGpu::Wait()
{
	constexpr DWORD patience = 2000;
	bool done = false;
	if (fence) {
		CheckMedia(signaller->Signal(fence.Get(), ++signalled), "converting a picture");
		context->Flush();
		CheckMedia(fence->SetEventOnCompletion(signalled, reached.handle), "converting a picture");
		done = WaitForSingleObject(reached.handle, patience) == WAIT_OBJECT_0;
	} else {
		context->End(finished.Get());
		context->Flush();
		for (const ULONGLONG begin = GetTickCount64(); !(done = context->GetData(finished.Get(), nullptr, 0, 0) != S_FALSE) && GetTickCount64() - begin < patience;)
			Sleep(1);
	}
	CheckMedia(device->GetDeviceRemovedReason(), "converting a picture");
	if (!done)
		throw std::runtime_error("the card does not finish a picture");
}

void VideoGpu::Prepare(uint32_t from_width, uint32_t from_height, uint32_t width, uint32_t height)
{
	if (processor && source_width == from_width && source_height == from_height &&
		places[0].picture.width == width && places[0].picture.height == height)
		return;
	inputs.clear();
	processor.Reset();
	kinds.Reset();
	source_width = from_width;
	source_height = from_height;
	const D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, {60, 1}, from_width, from_height,
		{60, 1}, width, height, D3D11_VIDEO_USAGE_PLAYBACK_NORMAL};
	CheckMedia(video->CreateVideoProcessorEnumerator(&content, &kinds), "preparing the conversion");
	CheckMedia(video->CreateVideoProcessor(kinds.Get(), 0, &processor), "preparing the conversion");
	video_context->VideoProcessorSetStreamAutoProcessingMode(processor.Get(), 0, FALSE);
	static std::atomic<uint64_t> ids{};
	for (uint32_t i = 0; i < 2; ++i) {
		Place &place = places[i];
		place = {};
		D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
			D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_SHARED};
		CheckMedia(device->CreateTexture2D(&desc, nullptr, &place.texture), "creating a shared texture");
		ComPtr<IDXGIResource> shared;
		CheckMedia(place.texture.As(&shared), "sharing a texture");
		CheckMedia(shared->GetSharedHandle(&place.picture.texture), "sharing a texture");
		const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view{D3D11_VPOV_DIMENSION_TEXTURE2D};
		CheckMedia(video->CreateVideoProcessorOutputView(place.texture.Get(), kinds.Get(), &view, &place.view), "preparing the conversion");
		place.picture.width = width;
		place.picture.height = height;
		place.picture.place = i;
		place.picture.id = ++ids;
	}
}

SharedPicture VideoGpu::Convert(ID3D11Texture2D *decoded, UINT slice, const RECT &visible, const VideoColor &color,
	uint32_t place, uint32_t width, uint32_t height)
{
	D3D11_TEXTURE2D_DESC desc;
	decoded->GetDesc(&desc);
	Prepare(desc.Width, desc.Height, width, height);
	if (inputs.size() > 64)
		inputs.clear(); // the decoder has moved on to other textures
	auto &input = inputs[{decoded, slice}];
	if (!input) {
		D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC view{0, D3D11_VPIV_DIMENSION_TEXTURE2D};
		view.Texture2D.ArraySlice = slice;
		CheckMedia(video->CreateVideoProcessorInputView(decoded, kinds.Get(), &view, &input), "preparing the conversion");
	}
	D3D11_VIDEO_PROCESSOR_COLOR_SPACE from{}, to{};
	from.YCbCr_Matrix = !color.bt601;
	from.Nominal_Range = color.full_range ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
	to.RGB_Range = 0; // full
	to.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
	const RECT whole{0, 0, LONG(width), LONG(height)};
	video_context->VideoProcessorSetStreamFrameFormat(processor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
	video_context->VideoProcessorSetStreamColorSpace(processor.Get(), 0, &from);
	video_context->VideoProcessorSetOutputColorSpace(processor.Get(), &to);
	video_context->VideoProcessorSetStreamSourceRect(processor.Get(), 0, TRUE, &visible);
	video_context->VideoProcessorSetStreamDestRect(processor.Get(), 0, TRUE, &whole);
	video_context->VideoProcessorSetOutputTargetRect(processor.Get(), TRUE, &whole);
	video_context->VideoProcessorSetOutputAlphaFillMode(processor.Get(), D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE_OPAQUE, 0);
	D3D11_VIDEO_PROCESSOR_STREAM stream{TRUE};
	stream.pInputSurface = input.Get();
	CheckMedia(video_context->VideoProcessorBlt(processor.Get(), places[place].view.Get(), 0, 1, &stream), "converting a picture");
	Wait();
	return places[place].picture;
}
}
