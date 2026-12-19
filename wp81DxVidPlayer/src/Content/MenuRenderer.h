#pragma once

// The menu: one row per camera (thumbnail, name, state, address), and a row to refresh the list. Drawn with Direct2D, scrolled by dragging.

#include <map>
#include <string>
#include "../Common/DeviceResources.h"
#include "../Net/CameraList.h"

namespace wp81DxVidPlayer
{
	class MenuRenderer
	{
	public:
		enum Action { None, Refresh, Play };

		MenuRenderer(const std::shared_ptr<DX::DeviceResources>& deviceResources);
		void CreateDeviceDependentResources();
		void ReleaseDeviceDependentResources();

		void SetList(const CameraListSnapshot& list) { m_list = list; }
		void SetLast(const std::string& id) { m_last = id; }	// highlighted
		void Render();

		// Positions in DIPs. PointerReleased gives what was tapped, and the camera for Play.
		void PointerPressed(float y);
		void PointerMoved(float y);
		Action PointerReleased(float y, CameraInfo& camera);
		void PointerLost() { m_pressed = false; }

	private:
		struct Thumb
		{
			std::shared_ptr<std::vector<uint8_t>>	source;	// JPEG decoded
			Microsoft::WRL::ComPtr<ID2D1Bitmap1>	bitmap;
			float	width;	// DIPs. ID2D1Bitmap::GetSize() can't be used: clang and the system don't return a structure the same way.
			float	height;

			Thumb() : width(0), height(0) {}
		};

		int RowAt(float y) const;	// index of the camera, the number of cameras for "Refresh", -1 outside
		void ClampScroll();
		void UpdateThumb(const CameraInfo& camera);
		HRESULT DecodeThumb(const std::vector<uint8_t>& jpeg, Thumb& thumb);
		void Text(const std::wstring& text, IDWriteTextFormat* format, const D2D1_RECT_F& rect, ID2D1Brush* brush);

		std::shared_ptr<DX::DeviceResources> m_deviceResources;
		CameraListSnapshot				m_list;
		std::string						m_last;
		std::map<std::string, Thumb>	m_thumbs;

		float	m_scroll;
		bool	m_pressed;
		bool	m_dragged;
		float	m_pressY;
		float	m_pressScroll;
		std::string	m_pressId;	// the list may change before the release
		int		m_pressRow;

		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>	m_whiteBrush;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>	m_grayBrush;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>	m_greenBrush;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>	m_rowBrush;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>	m_pressedBrush;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>	m_lastBrush;
		Microsoft::WRL::ComPtr<ID2D1DrawingStateBlock>	m_stateBlock;
		Microsoft::WRL::ComPtr<IDWriteTextFormat>		m_titleFormat;
		Microsoft::WRL::ComPtr<IDWriteTextFormat>		m_nameFormat;
		Microsoft::WRL::ComPtr<IDWriteTextFormat>		m_textFormat;
		Microsoft::WRL::ComPtr<IDWriteTextFormat>		m_centerFormat;
	};
}
