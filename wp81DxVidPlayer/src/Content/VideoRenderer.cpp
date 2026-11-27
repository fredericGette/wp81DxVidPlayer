#include "VideoRenderer.h"
#include "../Common/DirectXHelper.h"

using namespace wp81DxVidPlayer;
using namespace Microsoft::WRL;

namespace
{
	const size_t MAX_INPUT_VIEWS = 32;
}

VideoRenderer::VideoRenderer(const std::shared_ptr<DX::DeviceResources>& deviceResources) :
	m_deviceResources(deviceResources),
	m_inWidth(0),
	m_inHeight(0),
	m_outWidth(0),
	m_outHeight(0),
	m_frameIndex(0),
	m_hasFrame(false),
	m_failed(false)
{
	ZeroMemory(&m_crop, sizeof(m_crop));
	CreateDeviceDependentResources();
}

void VideoRenderer::CreateDeviceDependentResources()
{
	HRESULT hr = m_deviceResources->GetD3DDevice()->QueryInterface(IID_PPV_ARGS(&m_videoDevice));
	if (SUCCEEDED(hr))
	{
		hr = m_deviceResources->GetD3DDeviceContext()->QueryInterface(IID_PPV_ARGS(&m_videoContext));
	}
	DX::Log("VideoRenderer: ID3D11VideoDevice/ID3D11VideoContext hr=0x%08X", (unsigned)hr);
	if (FAILED(hr))
	{
		m_failed = true;
	}
}

void VideoRenderer::ReleaseDeviceDependentResources()
{
	m_inputViews.clear();
	m_bitmap.Reset();
	m_outputView.Reset();
	m_rgbTexture.Reset();
	m_processor.Reset();
	m_enumerator.Reset();
	m_videoContext.Reset();
	m_videoDevice.Reset();
	m_inWidth = m_inHeight = m_outWidth = m_outHeight = 0;
	m_hasFrame = false;
}

// (Re)creates the video processor and the RGB texture for the size of the frames.
bool VideoRenderer::Configure(const DecodedFrame& frame)
{
	m_inputViews.clear();
	m_bitmap.Reset();
	m_outputView.Reset();
	m_rgbTexture.Reset();
	m_processor.Reset();
	m_enumerator.Reset();
	m_hasFrame = false;

	m_inWidth = frame.width;
	m_inHeight = frame.height;
	m_crop = frame.crop;
	m_outWidth = (UINT)(frame.crop.right - frame.crop.left);
	m_outHeight = (UINT)(frame.crop.bottom - frame.crop.top);

	D3D11_VIDEO_PROCESSOR_CONTENT_DESC content = {};
	content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
	content.InputFrameRate.Numerator = 30;
	content.InputFrameRate.Denominator = 1;
	content.InputWidth = m_inWidth;
	content.InputHeight = m_inHeight;
	content.OutputFrameRate = content.InputFrameRate;
	content.OutputWidth = m_outWidth;
	content.OutputHeight = m_outHeight;
	content.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;

	HRESULT hr = m_videoDevice->CreateVideoProcessorEnumerator(&content, &m_enumerator);
	DX::Log("VideoRenderer: CreateVideoProcessorEnumerator(%ux%u -> %ux%u) hr=0x%08X", m_inWidth, m_inHeight, m_outWidth, m_outHeight, (unsigned)hr);
	if (FAILED(hr)) return false;

	UINT nv12 = 0, opaque = 0, bgra = 0;
	m_enumerator->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &nv12);
	m_enumerator->CheckVideoProcessorFormat(DXGI_FORMAT_420_OPAQUE, &opaque);
	m_enumerator->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &bgra);
	DX::Log("VideoRenderer: format support NV12=0x%X 420_OPAQUE=0x%X BGRA=0x%X", nv12, opaque, bgra);

	hr = m_videoDevice->CreateVideoProcessor(m_enumerator.Get(), 0, &m_processor);
	DX::Log("VideoRenderer: CreateVideoProcessor hr=0x%08X", (unsigned)hr);
	if (FAILED(hr)) return false;

	D3D11_TEXTURE2D_DESC desc = {};
	desc.Width = m_outWidth;
	desc.Height = m_outHeight;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	hr = m_deviceResources->GetD3DDevice()->CreateTexture2D(&desc, nullptr, &m_rgbTexture);
	if (FAILED(hr))
	{
		DX::Log("VideoRenderer: CreateTexture2D(BGRA %ux%u) hr=0x%08X", m_outWidth, m_outHeight, (unsigned)hr);
		return false;
	}

	D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDesc = {};
	outputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
	outputDesc.Texture2D.MipSlice = 0;
	hr = m_videoDevice->CreateVideoProcessorOutputView(m_rgbTexture.Get(), m_enumerator.Get(), &outputDesc, &m_outputView);
	DX::Log("VideoRenderer: CreateVideoProcessorOutputView hr=0x%08X", (unsigned)hr);
	if (FAILED(hr)) return false;

	ComPtr<IDXGISurface> surface;
	hr = m_rgbTexture.As(&surface);
	if (SUCCEEDED(hr))
	{
		D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
			D2D1_BITMAP_OPTIONS_NONE,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
		hr = m_deviceResources->GetD2DDeviceContext()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &m_bitmap);
	}
	DX::Log("VideoRenderer: CreateBitmapFromDxgiSurface hr=0x%08X", (unsigned)hr);
	if (FAILED(hr)) return false;

	// Source: the visible part of the decoded surface; destination: the whole RGB texture.
	RECT dest = { 0, 0, (LONG)m_outWidth, (LONG)m_outHeight };
	m_videoContext->VideoProcessorSetStreamFrameFormat(m_processor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
	m_videoContext->VideoProcessorSetStreamSourceRect(m_processor.Get(), 0, TRUE, &m_crop);
	m_videoContext->VideoProcessorSetStreamDestRect(m_processor.Get(), 0, TRUE, &dest);
	m_videoContext->VideoProcessorSetOutputTargetRect(m_processor.Get(), TRUE, &dest);

	// H.264 from the phone's encoder: BT.601, studio range (16-235). Output: full range RGB.
	D3D11_VIDEO_PROCESSOR_COLOR_SPACE inputColor = {};
	inputColor.YCbCr_Matrix = 0;	// BT.601
	inputColor.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
	m_videoContext->VideoProcessorSetStreamColorSpace(m_processor.Get(), 0, &inputColor);
	D3D11_VIDEO_PROCESSOR_COLOR_SPACE outputColor = {};
	outputColor.RGB_Range = 0;		// 0-255
	m_videoContext->VideoProcessorSetOutputColorSpace(m_processor.Get(), &outputColor);

	// No automatic processing (denoise, edge enhancement...): it costs time.
	m_videoContext->VideoProcessorSetStreamAutoProcessingMode(m_processor.Get(), 0, FALSE);
	return true;
}

ID3D11VideoProcessorInputView* VideoRenderer::GetInputView(ID3D11Texture2D* texture, UINT subresource)
{
	for (size_t i = 0; i < m_inputViews.size(); i++)
	{
		if (m_inputViews[i].texture.Get() == texture && m_inputViews[i].subresource == subresource)
		{
			return m_inputViews[i].view.Get();
		}
	}
	if (m_inputViews.size() >= MAX_INPUT_VIEWS)
	{
		m_inputViews.clear();	// the decoder reallocated its surfaces
	}

	D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC desc = {};
	desc.FourCC = 0;
	desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
	desc.Texture2D.MipSlice = 0;
	desc.Texture2D.ArraySlice = subresource;
	InputView entry;
	HRESULT hr = m_videoDevice->CreateVideoProcessorInputView(texture, m_enumerator.Get(), &desc, &entry.view);
	if (FAILED(hr))
	{
		DX::Log("VideoRenderer: CreateVideoProcessorInputView(slice %u) hr=0x%08X", subresource, (unsigned)hr);
		return nullptr;
	}
	if (m_inputViews.empty())
	{
		D3D11_TEXTURE2D_DESC td;
		texture->GetDesc(&td);
		DX::Log("VideoRenderer: decoder surface %ux%u format %u array %u bind 0x%X", td.Width, td.Height, (unsigned)td.Format, td.ArraySize, td.BindFlags);
	}
	entry.texture = texture;
	entry.subresource = subresource;
	m_inputViews.push_back(entry);
	return entry.view.Get();
}

bool VideoRenderer::Convert(const DecodedFrame& frame)
{
	if (m_failed || !frame.texture) return false;

	if (frame.width != m_inWidth || frame.height != m_inHeight ||
		frame.crop.left != m_crop.left || frame.crop.top != m_crop.top ||
		frame.crop.right != m_crop.right || frame.crop.bottom != m_crop.bottom || !m_processor)
	{
		if (!Configure(frame))
		{
			m_failed = true;
			return false;
		}
	}

	ID3D11VideoProcessorInputView* inputView = GetInputView(frame.texture.Get(), frame.subresource);
	if (inputView == nullptr)
	{
		m_failed = true;
		return false;
	}

	D3D11_VIDEO_PROCESSOR_STREAM stream = {};
	stream.Enable = TRUE;
	stream.pInputSurface = inputView;
	HRESULT hr = m_videoContext->VideoProcessorBlt(m_processor.Get(), m_outputView.Get(), m_frameIndex++, 1, &stream);
	if (FAILED(hr))
	{
		DX::Log("VideoRenderer: VideoProcessorBlt hr=0x%08X", (unsigned)hr);
		m_failed = true;
		return false;
	}
	m_hasFrame = true;
	return true;
}

void VideoRenderer::Render()
{
	ID2D1DeviceContext* context = m_deviceResources->GetD2DDeviceContext();
	DX::Size logical = m_deviceResources->GetLogicalSize();

	context->BeginDraw();
	context->SetTransform(m_deviceResources->GetOrientationTransform2D());
	context->Clear(D2D1::ColorF(D2D1::ColorF::Black));

	if (m_hasFrame && m_bitmap && m_outWidth > 0 && m_outHeight > 0)
	{
		// The video (landscape) is rotated 90 degrees to the right to fill the portrait screen:
		// its width runs along the screen's height. Fit it, keeping its aspect ratio.
		float scale = logical.Width / m_outHeight;
		if (logical.Height / m_outWidth < scale) scale = logical.Height / m_outWidth;
		float w = m_outWidth * scale;
		float h = m_outHeight * scale;
		// Centered on the origin, rotated clockwise, then moved to the center of the screen.
		context->SetTransform(
			D2D1::Matrix3x2F::Rotation(90.0f) *
			D2D1::Matrix3x2F::Translation(logical.Width / 2, logical.Height / 2) *
			m_deviceResources->GetOrientationTransform2D());
		context->DrawBitmap(m_bitmap.Get(), D2D1::RectF(-w / 2, -h / 2, w / 2, h / 2), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
		context->SetTransform(m_deviceResources->GetOrientationTransform2D());
	}

	HRESULT hr = context->EndDraw();
	if (hr != D2DERR_RECREATE_TARGET)
	{
		DX::ThrowIfFailed(hr);
	}
}
