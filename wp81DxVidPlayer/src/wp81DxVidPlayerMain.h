#pragma once

#include "Common/DeviceResources.h"
#include "Content/VideoRenderer.h"
#include "Content/StatusTextRenderer.h"
#include "Content/MenuRenderer.h"
#include "Net/CameraList.h"
#include "Video/H264Decoder.h"
#include "Video/H264Parser.h"
#include "Video/FrameMailbox.h"
#include "Video/NetStream.h"

// A menu lists the cameras (phones running wp81Agent); the one tapped is played until the Back key.
// Plays the raw H.264 stream of the camera with the lowest latency, like
// ffplay -fflags nobuffer -flags low_delay -probesize 32 -analyzeduration 0 -framedrop -vf setpts=0 -f h264 tcp://<server>:5000
namespace wp81DxVidPlayer
{
	// Port of the live stream of wp81Agent (its default CameraPort: the port isn't in the reports of the phones).
	static const unsigned short SERVER_PORT = 5000;

	class wp81DxVidPlayerMain : public DX::IDeviceNotify
	{
	public:
		wp81DxVidPlayerMain(const std::shared_ptr<DX::DeviceResources>& deviceResources);
		~wp81DxVidPlayerMain();
		void CreateWindowSizeDependentResources();
		void Update();
		bool Render();

		// Suspending closes the connections, Resuming goes on where the application was: menu or camera.
		void Suspend();
		void Resume();

		// Touch, in DIPs
		void PointerPressed(float y);
		void PointerMoved(float y);
		void PointerReleased(float y);
		void PointerLost();

		// Back key: from the video to the menu. Returns false in the menu (the system leaves the application).
		bool GoBack();

		// IDeviceNotify
		virtual void OnDeviceLost();
		virtual void OnDeviceRestored();

	private:
		void Play(const CameraInfo& camera);
		void StartStreaming();
		void StopStreaming();

		// Network thread
		void OnData(const uint8_t* data, size_t size);
		void OnAccessUnit(H264AccessUnit& au);
		void OnState(NetStream::State state);

		void UpdateStatusText();

		std::shared_ptr<DX::DeviceResources> m_deviceResources;

		std::unique_ptr<VideoRenderer>		m_videoRenderer;
		std::unique_ptr<StatusTextRenderer>	m_statusRenderer;
		std::unique_ptr<MenuRenderer>		m_menuRenderer;

		CameraList					m_cameras;		// its thread only runs while the menu is displayed
		LONG						m_listVersion;
		bool						m_playing;		// false: menu
		CameraInfo					m_camera;		// the one played

		H264Decoder					m_decoder;
		bool						m_decoderReady;
		std::unique_ptr<H264Parser>	m_parser;		// network thread
		bool						m_waitKeyframe;	// network thread
		FrameMailbox				m_mailbox;
		NetStream					m_net;
		bool						m_showStatus;
		std::string					m_lastError;

		// Statistics of the current second (m_statsLock).
		struct Stats
		{
			LONG		received;		// access units
			LONG		skipped;		// before the first keyframe
			LONG		decoded;
			LONG		shown;
			LONGLONG	decodeSum;		// QPC ticks: access unit complete -> frame decoded
			LONGLONG	decodeMax;
			LONGLONG	screenSum;		// QPC ticks: access unit complete -> frame converted for the screen
			LONGLONG	screenMax;
		};
		SRWLOCK		m_statsLock;
		Stats		m_stats;
		LONG		m_lastDropped;
		LONGLONG	m_lastBytes;
		LONGLONG	m_statsStart;
		LONGLONG	m_qpcFrequency;
		std::wstring m_statsText;
	};
}
