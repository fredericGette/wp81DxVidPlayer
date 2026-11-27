#pragma once

#include "Common/DeviceResources.h"
#include "Content/VideoRenderer.h"
#include "Content/StatusTextRenderer.h"
#include "Video/H264Decoder.h"
#include "Video/H264Parser.h"
#include "Video/FrameMailbox.h"
#include "Video/NetStream.h"

// Plays the raw H.264 stream of wp81vidcam with the lowest latency, like
// ffplay -fflags nobuffer -flags low_delay -probesize 32 -analyzeduration 0 -framedrop -vf setpts=0 -f h264 tcp://<server>:5000
namespace wp81DxVidPlayer
{
	// Server streaming the video ("wp81vidcam -p 5000").
	static const char* const SERVER_IP = "192.168.1.34";
	static const unsigned short SERVER_PORT = 5000;

	class wp81DxVidPlayerMain : public DX::IDeviceNotify
	{
	public:
		wp81DxVidPlayerMain(const std::shared_ptr<DX::DeviceResources>& deviceResources);
		~wp81DxVidPlayerMain();
		void CreateWindowSizeDependentResources();
		void Update();
		bool Render();

		// Connects to the server (start, Resuming) / disconnects (Suspending).
		void StartStreaming();
		void StopStreaming();

		// Shows or hides the status text (tap on the screen).
		void ToggleStatus() { m_showStatus = !m_showStatus; }

		// IDeviceNotify
		virtual void OnDeviceLost();
		virtual void OnDeviceRestored();

	private:
		// Network thread
		void OnData(const uint8_t* data, size_t size);
		void OnAccessUnit(H264AccessUnit& au);
		void OnState(NetStream::State state);

		void UpdateStatusText();

		std::shared_ptr<DX::DeviceResources> m_deviceResources;

		std::unique_ptr<VideoRenderer>		m_videoRenderer;
		std::unique_ptr<StatusTextRenderer>	m_statusRenderer;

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
