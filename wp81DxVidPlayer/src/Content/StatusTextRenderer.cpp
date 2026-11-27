#include "StatusTextRenderer.h"

#include "../Common/DirectXHelper.h"

using namespace wp81DxVidPlayer;

StatusTextRenderer::StatusTextRenderer(const std::shared_ptr<DX::DeviceResources>& deviceResources) :
	m_deviceResources(deviceResources)
{
	ZeroMemory(&m_textMetrics, sizeof(DWRITE_TEXT_METRICS));

	DX::ThrowIfFailed(
		m_deviceResources->GetDWriteFactory()->CreateTextFormat(
			L"Segoe UI",
			nullptr,
			DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_FONT_STYLE_NORMAL,
			DWRITE_FONT_STRETCH_NORMAL,
			14.0f,
			L"en-US",
			&m_textFormat
			)
		);
	DX::ThrowIfFailed(m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR));
	DX::ThrowIfFailed(m_textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING));
	DX::ThrowIfFailed(m_deviceResources->GetD2DFactory()->CreateDrawingStateBlock(&m_stateBlock));

	CreateDeviceDependentResources();
}

void StatusTextRenderer::SetText(const std::wstring& text)
{
	if (text == m_text && m_textLayout) return;
	m_text = text;

	DX::ThrowIfFailed(
		m_deviceResources->GetDWriteFactory()->CreateTextLayout(
			m_text.c_str(),
			(uint32_t)m_text.length(),
			m_textFormat.Get(),
			1000.0f,	// max width
			200.0f,		// max height
			&m_textLayout
			)
		);
	DX::ThrowIfFailed(m_textLayout->GetMetrics(&m_textMetrics));
}

void StatusTextRenderer::Render()
{
	if (!m_textLayout || m_text.empty()) return;

	ID2D1DeviceContext* context = m_deviceResources->GetD2DDeviceContext();

	context->SaveDrawingState(m_stateBlock.Get());
	context->BeginDraw();

	const float margin = 4.0f;
	context->SetTransform(D2D1::Matrix3x2F::Translation(margin, margin) * m_deviceResources->GetOrientationTransform2D());

	// Dark background, so the text stays readable over the video.
	context->FillRectangle(
		D2D1::RectF(-margin, -margin, m_textMetrics.widthIncludingTrailingWhitespace + margin, m_textMetrics.height + margin),
		m_backBrush.Get());
	context->DrawTextLayout(D2D1::Point2F(0.f, 0.f), m_textLayout.Get(), m_textBrush.Get());

	// Ignore D2DERR_RECREATE_TARGET: the device is lost, handled by the next Present.
	HRESULT hr = context->EndDraw();
	if (hr != D2DERR_RECREATE_TARGET)
	{
		DX::ThrowIfFailed(hr);
	}

	context->RestoreDrawingState(m_stateBlock.Get());
}

void StatusTextRenderer::CreateDeviceDependentResources()
{
	DX::ThrowIfFailed(
		m_deviceResources->GetD2DDeviceContext()->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &m_textBrush));
	DX::ThrowIfFailed(
		m_deviceResources->GetD2DDeviceContext()->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.5f), &m_backBrush));
}

void StatusTextRenderer::ReleaseDeviceDependentResources()
{
	m_textBrush.Reset();
	m_backBrush.Reset();
}
