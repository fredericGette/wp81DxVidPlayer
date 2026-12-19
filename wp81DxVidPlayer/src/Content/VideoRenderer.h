#pragma once

// Displays the decoded frames:
// - the D3D11 video processor (hardware) converts the NV12 decoder surface to a BGRA texture of the size of the video,
// - Direct2D draws that texture on the screen, scaled to fit (black bars), with the orientation transform of the display.
// Render thread only, with the device lock held (the decoder uses the same device).

#include "../Common/DeviceResources.h"
#include "../Video/H264Decoder.h"

namespace wp81DxVidPlayer
{
	class VideoRenderer
	{
	public:
		VideoRenderer(const std::shared_ptr<DX::DeviceResources>& deviceResources);
		void CreateDeviceDependentResources();
		void ReleaseDeviceDependentResources();

		// Converts the frame into the RGB texture. Returns false on error (logged once).
		bool Convert(const DecodedFrame& frame);
		// Draws the last converted frame (or a black screen).
		void Render();

		// Forgets the last frame (another camera): black screen until the next one.
		void Clear() { m_hasFrame = false; }

		bool HasFrame() const { return m_hasFrame; }
		UINT VideoWidth() const { return m_hasFrame ? m_outWidth : 0; }
		UINT VideoHeight() const { return m_hasFrame ? m_outHeight : 0; }

	private:
		bool Configure(const DecodedFrame& frame);
		ID3D11VideoProcessorInputView* GetInputView(ID3D11Texture2D* texture, UINT subresource);

		std::shared_ptr<DX::DeviceResources> m_deviceResources;

		Microsoft::WRL::ComPtr<ID3D11VideoDevice>				m_videoDevice;
		Microsoft::WRL::ComPtr<ID3D11VideoContext>				m_videoContext;
		Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator>	m_enumerator;
		Microsoft::WRL::ComPtr<ID3D11VideoProcessor>			m_processor;
		Microsoft::WRL::ComPtr<ID3D11Texture2D>					m_rgbTexture;
		Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView>	m_outputView;
		Microsoft::WRL::ComPtr<ID2D1Bitmap1>					m_bitmap;

		// Input views of the decoder's surfaces (texture array slices), created once.
		struct InputView
		{
			Microsoft::WRL::ComPtr<ID3D11Texture2D>					texture;
			UINT													subresource;
			Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView>	view;
		};
		std::vector<InputView>	m_inputViews;

		UINT	m_inWidth;		// decoded surface
		UINT	m_inHeight;
		RECT	m_crop;
		UINT	m_outWidth;		// visible video = RGB texture
		UINT	m_outHeight;
		UINT	m_frameIndex;
		bool	m_hasFrame;
		bool	m_failed;
	};
}
