#include "MenuRenderer.h"

#include "../Common/DirectXHelper.h"
#include "../Net/Http.h"

#include <stdio.h>

using namespace wp81DxVidPlayer;
using namespace Microsoft::WRL;

namespace
{
	// DIPs
	const float MARGIN = 12.0f;
	const float HEADER = 76.0f;			// title and message
	const float ROW = 84.0f;			// with the gap below it
	const float ROW_GAP = 6.0f;
	const float REFRESH_ROW = 56.0f;
	const float THUMB_WIDTH = 80.0f;
	const float THUMB_HEIGHT = 60.0f;
	const float DRAG = 10.0f;			// a longer move is a scroll, not a tap

	std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

	// "3 min ago"
	std::wstring Age(LONGLONG seconds)
	{
		wchar_t text[32];
		if (seconds < 60) return L"just now";
		if (seconds < 3600) swprintf_s(text, L"%d min ago", (int)(seconds / 60));
		else if (seconds < 48 * 3600) swprintf_s(text, L"%d h ago", (int)(seconds / 3600));
		else swprintf_s(text, L"%d days ago", (int)(seconds / 86400));
		return text;
	}

	// "20261219-120000" -> "19/12 12:00"
	std::wstring StemText(const std::string& stem)
	{
		if (stem.size() != 15) return L"none";
		return Wide(stem.substr(6, 2) + "/" + stem.substr(4, 2) + " " + stem.substr(9, 2) + ":" + stem.substr(11, 2));
	}

	std::wstring StateText(const CameraInfo& c)
	{
		if (c.ip.empty()) return L"No report from this phone";
		if (c.command != "camera") return L"Camera not started";
		if (c.status == "running" || c.status == "accepted") return L"Camera on";
		if (c.status == "camera_low_battery") return L"Stopped, low battery";
		return Wide(c.status);
	}
}

MenuRenderer::MenuRenderer(const std::shared_ptr<DX::DeviceResources>& deviceResources) :
	m_deviceResources(deviceResources),
	m_scroll(0),
	m_pressed(false),
	m_dragged(false),
	m_pressY(0),
	m_pressScroll(0),
	m_pressRow(-1)
{
	struct { float size; ComPtr<IDWriteTextFormat>* format; } formats[] =
		{ { 28.0f, &m_titleFormat }, { 20.0f, &m_nameFormat }, { 13.0f, &m_textFormat }, { 18.0f, &m_centerFormat } };
	for (auto& f : formats)
	{
		DX::ThrowIfFailed(m_deviceResources->GetDWriteFactory()->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, f.size, L"en-US", f.format->ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed((*f.format)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
	}
	DX::ThrowIfFailed(m_centerFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
	DX::ThrowIfFailed(m_centerFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
	DX::ThrowIfFailed(m_deviceResources->GetD2DFactory()->CreateDrawingStateBlock(&m_stateBlock));
	CreateDeviceDependentResources();
}

void MenuRenderer::CreateDeviceDependentResources()
{
	struct { UINT32 color; ComPtr<ID2D1SolidColorBrush>* brush; } brushes[] = {
		{ 0xFFFFFF, &m_whiteBrush }, { 0x9A9A9A, &m_grayBrush }, { 0x7BD88F, &m_greenBrush },
		{ 0x1E1E1E, &m_rowBrush }, { 0x3A3A3A, &m_pressedBrush }, { 0x3B9DE0, &m_lastBrush } };
	for (auto& b : brushes)
	{
		DX::ThrowIfFailed(m_deviceResources->GetD2DDeviceContext()->CreateSolidColorBrush(D2D1::ColorF(b.color), b.brush->ReleaseAndGetAddressOf()));
	}
}

void MenuRenderer::ReleaseDeviceDependentResources()
{
	m_whiteBrush.Reset();
	m_grayBrush.Reset();
	m_greenBrush.Reset();
	m_rowBrush.Reset();
	m_pressedBrush.Reset();
	m_lastBrush.Reset();
	m_thumbs.clear();
}

// Scaled to the pixels of the screen by WIC.
HRESULT MenuRenderer::DecodeThumb(const std::vector<uint8_t>& jpeg, Thumb& thumb)
{
	IWICImagingFactory2* wic = m_deviceResources->GetWicImagingFactory();
	ComPtr<IWICStream> stream;
	ComPtr<IWICBitmapDecoder> decoder;
	ComPtr<IWICBitmapFrameDecode> frame;
	ComPtr<IWICBitmapScaler> scaler;
	ComPtr<IWICFormatConverter> converter;
	UINT width = 0, height = 0;
	HRESULT hr = wic->CreateStream(&stream);
	if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory((BYTE*)jpeg.data(), (DWORD)jpeg.size());
	if (SUCCEEDED(hr)) hr = wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
	if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
	if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
	if (SUCCEEDED(hr) && (width == 0 || height == 0)) hr = E_FAIL;
	if (FAILED(hr)) return hr;

	float dpiX, dpiY;
	m_deviceResources->GetD2DDeviceContext()->GetDpi(&dpiX, &dpiY);
	float boxWidth = DX::ConvertDipsToPixels(THUMB_WIDTH, dpiX), boxHeight = DX::ConvertDipsToPixels(THUMB_HEIGHT, dpiY);
	float scale = boxWidth / width;
	if (boxHeight / height < scale) scale = boxHeight / height;
	UINT w = (UINT)(width * scale + 0.5f), h = (UINT)(height * scale + 0.5f);

	hr = wic->CreateBitmapScaler(&scaler);
	if (SUCCEEDED(hr)) hr = scaler->Initialize(frame.Get(), w ? w : 1, h ? h : 1, WICBitmapInterpolationModeFant);
	if (SUCCEEDED(hr)) hr = wic->CreateFormatConverter(&converter);
	if (SUCCEEDED(hr)) hr = converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
	if (SUCCEEDED(hr))
	{
		D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpiX, dpiY);
		ComPtr<ID2D1Bitmap1> bitmap;
		hr = m_deviceResources->GetD2DDeviceContext()->CreateBitmapFromWicBitmap(converter.Get(), &properties, &bitmap);
		if (SUCCEEDED(hr))
		{
			thumb.bitmap = bitmap;
			thumb.width = w * 96.0f / dpiX;
			thumb.height = h * 96.0f / dpiY;
		}
	}
	return hr;
}

void MenuRenderer::UpdateThumb(const CameraInfo& camera)
{
	if (!camera.thumb) return;
	Thumb& thumb = m_thumbs[camera.id];
	if (thumb.source != camera.thumb)
	{
		thumb.source = camera.thumb;
		HRESULT hr = DecodeThumb(*camera.thumb, thumb);	// on error, the previous one stays
		DX::Log("MenuRenderer: thumbnail %s %s hr=0x%08X", camera.id.c_str(), camera.thumbStem.c_str(), (unsigned)hr);
	}
}

void MenuRenderer::Text(const std::wstring& text, IDWriteTextFormat* format, const D2D1_RECT_F& rect, ID2D1Brush* brush)
{
	m_deviceResources->GetD2DDeviceContext()->DrawText(text.c_str(), (UINT32)text.size(), format, rect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void MenuRenderer::Render()
{
	ID2D1DeviceContext* context = m_deviceResources->GetD2DDeviceContext();
	const DX::Size screen = m_deviceResources->GetLogicalSize();
	const float right = screen.Width - MARGIN;
	const int count = (int)m_list.cameras.size();
	ClampScroll();

	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);
	const LONGLONG now = FileTimeToUnix(ft) + m_list.clockOffset;

	// Decoded before BeginDraw
	for (const CameraInfo& c : m_list.cameras) UpdateThumb(c);

	context->SaveDrawingState(m_stateBlock.Get());
	context->BeginDraw();
	context->SetTransform(m_deviceResources->GetOrientationTransform2D());
	context->Clear(D2D1::ColorF(D2D1::ColorF::Black));

	context->PushAxisAlignedClip(D2D1::RectF(0, HEADER, screen.Width, screen.Height), D2D1_ANTIALIAS_MODE_ALIASED);
	const int pressedRow = m_pressed && !m_dragged ? m_pressRow : -1;
	for (int i = 0; i < count; i++)
	{
		const CameraInfo& c = m_list.cameras[i];
		const float top = HEADER - m_scroll + i * ROW;
		const float bottom = top + ROW - ROW_GAP;
		if (bottom < HEADER || top > screen.Height) continue;
		context->FillRectangle(D2D1::RectF(MARGIN, top, right, bottom), i == pressedRow ? m_pressedBrush.Get() : m_rowBrush.Get());
		if (c.id == m_last) context->FillRectangle(D2D1::RectF(MARGIN - 6, top, MARGIN - 2, bottom), m_lastBrush.Get());

		const float left = MARGIN + 8, thumbTop = top + (ROW - ROW_GAP - THUMB_HEIGHT) / 2;
		const Thumb& thumb = m_thumbs[c.id];
		if (thumb.bitmap)
		{
			float x = left + (THUMB_WIDTH - thumb.width) / 2, y = thumbTop + (THUMB_HEIGHT - thumb.height) / 2;
			context->DrawBitmap(thumb.bitmap.Get(), D2D1::RectF(x, y, x + thumb.width, y + thumb.height));
		}

		const bool on = c.IsCamera();
		const float textLeft = left + THUMB_WIDTH + 12;
		Text(Wide(c.id), m_nameFormat.Get(), D2D1::RectF(textLeft, top + 4, right - 4, top + 32), on ? m_whiteBrush.Get() : m_grayBrush.Get());
		std::wstring state = StateText(c);
		if (c.reported) state += L", seen " + Age(now - c.reported);
		Text(state, m_textFormat.Get(), D2D1::RectF(textLeft, top + 34, right - 4, top + 53), on ? m_greenBrush.Get() : m_grayBrush.Get());
		Text(L"Picture " + StemText(c.thumbStem) + (c.ip.empty() ? L"" : L"  |  " + Wide(c.ip)), m_textFormat.Get(),
			D2D1::RectF(textLeft, top + 53, right - 4, top + 73), m_grayBrush.Get());
	}

	const float refreshTop = HEADER - m_scroll + count * ROW;
	D2D1_RECT_F refresh = D2D1::RectF(MARGIN, refreshTop, right, refreshTop + REFRESH_ROW);
	context->FillRectangle(refresh, pressedRow == count ? m_pressedBrush.Get() : m_rowBrush.Get());
	Text(m_list.loading ? L"Updating\x2026" : L"Refresh", m_centerFormat.Get(), refresh, m_whiteBrush.Get());
	context->PopAxisAlignedClip();

	Text(L"Cameras", m_titleFormat.Get(), D2D1::RectF(MARGIN, 8, right, 48), m_whiteBrush.Get());
	std::wstring message = m_list.error;
	if (!message.empty() && count) message += L". Last known list:";
	if (message.empty()) message = count ? L"Tap a camera to play it" : m_list.loading ? L"Loading\x2026" : L"No camera";
	Text(message, m_textFormat.Get(), D2D1::RectF(MARGIN, 48, right, 70), m_grayBrush.Get());

	// Ignore D2DERR_RECREATE_TARGET: the device is lost, handled by the next Present.
	HRESULT hr = context->EndDraw();
	if (hr != D2DERR_RECREATE_TARGET) DX::ThrowIfFailed(hr);
	context->RestoreDrawingState(m_stateBlock.Get());
}

int MenuRenderer::RowAt(float y) const
{
	if (y < HEADER) return -1;
	const int count = (int)m_list.cameras.size();
	const float position = y - HEADER + m_scroll;
	const int row = (int)(position / ROW);
	if (row < count) return row;
	return position - count * ROW < REFRESH_ROW ? count : -1;
}

void MenuRenderer::ClampScroll()
{
	float max = HEADER + m_list.cameras.size() * ROW + REFRESH_ROW + MARGIN - m_deviceResources->GetLogicalSize().Height;
	if (m_scroll > max) m_scroll = max;
	if (m_scroll < 0) m_scroll = 0;
}

void MenuRenderer::PointerPressed(float y)
{
	m_pressed = true;
	m_dragged = false;
	m_pressY = y;
	m_pressScroll = m_scroll;
	m_pressRow = RowAt(y);
	m_pressId = m_pressRow >= 0 && m_pressRow < (int)m_list.cameras.size() ? m_list.cameras[m_pressRow].id : "";
}

void MenuRenderer::PointerMoved(float y)
{
	if (!m_pressed) return;
	if (fabsf(y - m_pressY) > DRAG) m_dragged = true;
	if (!m_dragged) return;
	m_scroll = m_pressScroll + m_pressY - y;
	ClampScroll();
}

MenuRenderer::Action MenuRenderer::PointerReleased(float y, CameraInfo& camera)
{
	if (!m_pressed) return None;
	PointerMoved(y);
	m_pressed = false;
	if (m_dragged || m_pressRow < 0) return None;
	if (m_pressId.empty()) return Refresh;
	for (const CameraInfo& c : m_list.cameras)
	{
		if (c.id != m_pressId || c.ip.empty()) continue;
		camera = c;
		return Play;
	}
	return None;
}
