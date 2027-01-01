#pragma once
// Turns pictures the video engine decoded into textures the game's device can open.
#include "MediaVideo.h"
#include <d3d11_4.h>
#include <atomic>
#include <map>
#include <memory>

namespace Mira {
// All videos that play on a card share one of these. It stays for half a minute after the last of them,
// because a reload or a look around the corner brings them back, and making one takes long.
struct VideoDevice {
	static inline std::atomic<DWORD> linger{30000};
	const LUID card;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	ComPtr<ID3D11VideoDevice> video;
	ComPtr<ID3D11VideoContext> video_context;
	ComPtr<IMFDXGIDeviceManager> manager;
	VideoDevice(IDXGIAdapter *adapter, const LUID &card); // throws std::runtime_error
	static std::shared_ptr<VideoDevice> Get(IDXGIAdapter *adapter);
	// Ends the thread of a video, and the device with it unless another video wants it in time.
	static void Leave(std::shared_ptr<VideoDevice> device);
};

class VideoGpu {
	const std::shared_ptr<VideoDevice> owner;
	ID3D11Device *const device;
	ID3D11DeviceContext *const context;
	ID3D11VideoDevice *const video;
	ID3D11VideoContext *const video_context;
	ComPtr<ID3D11VideoProcessorEnumerator> kinds;
	ComPtr<ID3D11VideoProcessor> processor;
	// How to hear that the card is done: a fence wakes the thread, a query has to be asked.
	ComPtr<ID3D11DeviceContext4> signaller;
	ComPtr<ID3D11Fence> fence;
	struct Event {
		const HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		~Event() { CloseHandle(handle); }
	} reached;
	UINT64 signalled{};
	ComPtr<ID3D11Query> finished;
	struct Place {
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11VideoProcessorOutputView> view;
		SharedPicture picture;
	} places[2];
	std::map<std::pair<ID3D11Texture2D *, UINT>, ComPtr<ID3D11VideoProcessorInputView>> inputs;
	uint32_t source_width{}, source_height{};
	void Wait();
	void Prepare(uint32_t from_width, uint32_t from_height, uint32_t width, uint32_t height);
public:
	explicit VideoGpu(std::shared_ptr<VideoDevice> device); // throws std::runtime_error
	~VideoGpu();
	IMFDXGIDeviceManager *Manager() const { return owner->manager.Get(); }
	// Waits for the card, so that the picture is complete when somebody hears of it.
	SharedPicture Convert(ID3D11Texture2D *decoded, UINT slice, const RECT &visible, const VideoColor &color,
		uint32_t place, uint32_t width, uint32_t height);
	static bool Available() { return !!create_video_device; }
};
}
