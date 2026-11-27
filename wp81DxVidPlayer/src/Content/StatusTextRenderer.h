#pragma once

#include <string>
#include "../Common/DeviceResources.h"

namespace wp81DxVidPlayer
{
	// Draws the status text (connection, resolution, statistics) in the top left corner with Direct2D/DirectWrite.
	class StatusTextRenderer
	{
	public:
		StatusTextRenderer(const std::shared_ptr<DX::DeviceResources>& deviceResources);
		void CreateDeviceDependentResources();
		void ReleaseDeviceDependentResources();
		void SetText(const std::wstring& text);
		void Render();

	private:
		std::shared_ptr<DX::DeviceResources> m_deviceResources;

		std::wstring                                    m_text;
		DWRITE_TEXT_METRICS                             m_textMetrics;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>    m_textBrush;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>    m_backBrush;
		Microsoft::WRL::ComPtr<ID2D1DrawingStateBlock>  m_stateBlock;
		Microsoft::WRL::ComPtr<IDWriteTextLayout>       m_textLayout;
		Microsoft::WRL::ComPtr<IDWriteTextFormat>       m_textFormat;
	};
}
