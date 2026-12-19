#include "wp81DxVidPlayerMain.h"
#include "Common/DirectXHelper.h"

#include <stdio.h>

using namespace wp81DxVidPlayer;

namespace
{
	// Name of the last camera played, highlighted in the menu
	std::wstring LastCameraFile() { return DX::LocalFolderPath() + L"\\last.txt"; }

	LONGLONG Qpc()
	{
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		return t.QuadPart;
	}

	const char* StateName(NetStream::State state)
	{
		switch (state)
		{
		case NetStream::Connecting:		return "connecting";
		case NetStream::Connected:		return "connected";
		case NetStream::WaitingRetry:	return "waiting for the camera";
		default:						return "stopped";
		}
	}
}

wp81DxVidPlayerMain::wp81DxVidPlayerMain(const std::shared_ptr<DX::DeviceResources>& deviceResources) :
	m_deviceResources(deviceResources),
	m_listVersion(-1),
	m_playing(false),
	m_decoderReady(false),
	m_waitKeyframe(true),
	m_showStatus(true),
	m_lastDropped(0),
	m_lastBytes(0)
{
	m_deviceResources->RegisterDeviceNotify(this);

	InitializeSRWLock(&m_statsLock);
	ZeroMemory(&m_stats, sizeof(m_stats));
	LARGE_INTEGER f;
	QueryPerformanceFrequency(&f);
	m_qpcFrequency = f.QuadPart;
	m_statsStart = Qpc();

	m_videoRenderer = std::unique_ptr<VideoRenderer>(new VideoRenderer(m_deviceResources));
	m_statusRenderer = std::unique_ptr<StatusTextRenderer>(new StatusTextRenderer(m_deviceResources));

	m_menuRenderer = std::unique_ptr<MenuRenderer>(new MenuRenderer(m_deviceResources));
	std::string last;
	if (DX::ReadTextFile(LastCameraFile(), last)) m_menuRenderer->SetLast(last);

	m_decoderReady = m_decoder.Initialize(m_deviceResources->GetD3DDevice());
	if (!m_decoderReady)
	{
		m_lastError = std::string("Hardware decoder: ") + m_decoder.Error();
	}
	UpdateStatusText();
	m_cameras.Start();
}

wp81DxVidPlayerMain::~wp81DxVidPlayerMain()
{
	Suspend();
	m_deviceResources->RegisterDeviceNotify(nullptr);
}

void wp81DxVidPlayerMain::Suspend()
{
	m_cameras.Stop();
	StopStreaming();
}

void wp81DxVidPlayerMain::Resume()
{
	if (m_playing) StartStreaming();
	else m_cameras.Start();
}

void wp81DxVidPlayerMain::Play(const CameraInfo& camera)
{
	DX::Log("Play %s (%s)", camera.id.c_str(), camera.ip.c_str());
	m_cameras.Stop();	// no other traffic during the video
	m_camera = camera;
	m_playing = true;
	m_menuRenderer->SetLast(camera.id);
	DX::WriteBinaryFile(LastCameraFile(), camera.id.data(), camera.id.size());

	// Nothing of the previous camera: the network thread is stopped, and StopStreaming emptied the mailbox.
	m_videoRenderer->Clear();
	AcquireSRWLockExclusive(&m_statsLock);
	ZeroMemory(&m_stats, sizeof(m_stats));
	ReleaseSRWLockExclusive(&m_statsLock);
	StartStreaming();
	UpdateStatusText();
}

bool wp81DxVidPlayerMain::GoBack()
{
	if (!m_playing) return false;
	DX::Log("Back to the menu");
	StopStreaming();
	m_playing = false;
	m_videoRenderer->Clear();
	m_cameras.Start();
	return true;
}

void wp81DxVidPlayerMain::PointerPressed(float y)
{
	if (m_playing) m_showStatus = !m_showStatus;
	else m_menuRenderer->PointerPressed(y);
}

void wp81DxVidPlayerMain::PointerMoved(float y)
{
	if (!m_playing) m_menuRenderer->PointerMoved(y);
}

void wp81DxVidPlayerMain::PointerReleased(float y)
{
	if (m_playing) return;
	CameraInfo camera;
	switch (m_menuRenderer->PointerReleased(y, camera))
	{
	case MenuRenderer::Play:	Play(camera); break;
	case MenuRenderer::Refresh:	m_cameras.Refresh(); break;
	default:					break;
	}
}

void wp81DxVidPlayerMain::PointerLost()
{
	m_menuRenderer->PointerLost();
}

void wp81DxVidPlayerMain::StartStreaming()
{
	if (!m_decoderReady) return;	// the error stays on the screen
	m_net.Start(m_camera.ip.c_str(), SERVER_PORT,
		[this](const uint8_t* data, size_t size) { OnData(data, size); },
		[this](NetStream::State state) { OnState(state); });
}

void wp81DxVidPlayerMain::StopStreaming()
{
	m_net.Stop();
	m_mailbox.Clear();
}

// Network thread: a new connection starts a new stream.
void wp81DxVidPlayerMain::OnState(NetStream::State state)
{
	DX::Log("State: %s", StateName(state));
	if (state == NetStream::Connected)
	{
		// "-probesize 32 -analyzeduration 0": no analysis of the stream, the first keyframe starts the video.
		m_parser = std::unique_ptr<H264Parser>(new H264Parser([this](H264AccessUnit& au) { OnAccessUnit(au); }));
		m_waitKeyframe = true;
		m_decoder.Flush();
	}
}

void wp81DxVidPlayerMain::OnData(const uint8_t* data, size_t size)
{
	if (m_parser) m_parser->Push(data, size);
}

// Network thread: one complete frame. Decoded at once ("-fflags nobuffer").
void wp81DxVidPlayerMain::OnAccessUnit(H264AccessUnit& au)
{
	LONGLONG received = Qpc();

	AcquireSRWLockExclusive(&m_statsLock);
	m_stats.received++;
	if (m_waitKeyframe && !(au.keyframe && au.hasSps)) m_stats.skipped++;
	ReleaseSRWLockExclusive(&m_statsLock);

	if (m_waitKeyframe)
	{
		if (!(au.keyframe && au.hasSps)) return;
		m_waitKeyframe = false;
		DX::Log("First keyframe: SPS %dx%d, %u bytes", m_parser->Width(), m_parser->Height(), (unsigned)au.data.size());
	}

	// The decoder uses the device (DXVA) from its own threads too: don't hold the device lock while calling it
	// (SetOutputType after a stream change deadlocked). The device is multithread protected.
	bool ok = true;
	if (au.hasSps && !m_decoder.IsConfiguredFor(m_parser->Width(), m_parser->Height()))
	{
		ok = m_decoder.Configure(m_parser->Width(), m_parser->Height());
	}
	if (ok) ok = m_decoder.Decode(au.data.data(), au.data.size(), au.keyframe, received, [this](DecodedFrame& frame)
	{
		LONGLONG delay = frame.decodedQpc - frame.receivedQpc;
		AcquireSRWLockExclusive(&m_statsLock);
		m_stats.decoded++;
		m_stats.decodeSum += delay;
		if (delay > m_stats.decodeMax) m_stats.decodeMax = delay;
		ReleaseSRWLockExclusive(&m_statsLock);

		// "-framedrop": replaces the frame not yet displayed, if any.
		m_mailbox.Put(frame);
	});

	if (!ok)
	{
		// Restart on the next keyframe.
		m_waitKeyframe = true;
		m_decoder.Flush();
	}
}

void wp81DxVidPlayerMain::CreateWindowSizeDependentResources()
{
}

void wp81DxVidPlayerMain::Update()
{
	if (!m_playing)
	{
		LONG version = m_cameras.Version();
		if (version != m_listVersion)
		{
			m_listVersion = version;
			m_menuRenderer->SetList(m_cameras.Get());
		}
		return;
	}

	LONGLONG now = Qpc();
	if (now - m_statsStart >= m_qpcFrequency)
	{
		UpdateStatusText();
	}
}

void wp81DxVidPlayerMain::UpdateStatusText()
{
	LONGLONG now = Qpc();
	double seconds = (double)(now - m_statsStart) / m_qpcFrequency;
	if (seconds <= 0) seconds = 1;
	m_statsStart = now;

	AcquireSRWLockExclusive(&m_statsLock);
	Stats s = m_stats;
	ZeroMemory(&m_stats, sizeof(m_stats));
	ReleaseSRWLockExclusive(&m_statsLock);

	LONG dropped = m_mailbox.Dropped();
	LONG droppedNow = dropped - m_lastDropped;
	m_lastDropped = dropped;
	LONGLONG bytes = m_net.BytesReceived();
	LONGLONG bytesNow = bytes - m_lastBytes;
	m_lastBytes = bytes;
	if (bytesNow < 0) bytesNow = 0;

	double ms = 1000.0 / m_qpcFrequency;
	double decodeAvg = s.decoded ? s.decodeSum * ms / s.decoded : 0;
	double screenAvg = s.shown ? s.screenSum * ms / s.shown : 0;

	wchar_t line[512];
	if (!m_lastError.empty())
	{
		swprintf_s(line, L"ERROR: %S", m_lastError.c_str());
	}
	else
	{
		swprintf_s(line,
			L"%S %S:%u %S\n%ux%u | hardware decoder\n"
			L"in %.0f  decoded %.0f  shown %.0f  dropped %ld fps | %.0f kbit/s\n"
			L"decode %.0f/%.0f ms | to screen %.0f/%.0f ms (avg/max)",
			m_camera.id.c_str(), m_camera.ip.c_str(), (unsigned)SERVER_PORT, StateName(m_net.GetState()),
			m_videoRenderer->VideoWidth(), m_videoRenderer->VideoHeight(),
			s.received / seconds, s.decoded / seconds, s.shown / seconds, droppedNow,
			bytesNow * 8 / 1000.0 / seconds,
			decodeAvg, s.decodeMax * ms, screenAvg, s.screenMax * ms);

		if (m_net.GetState() == NetStream::Connected)
		{
			DX::Log("in %ld skipped %ld decoded %ld shown %ld dropped %ld | %lld bytes | decode %.1f/%.1f ms | screen %.1f/%.1f ms",
				s.received, s.skipped, s.decoded, s.shown, droppedNow, bytesNow, decodeAvg, s.decodeMax * ms, screenAvg, s.screenMax * ms);
		}
	}
	m_statsText = line;
	m_statusRenderer->SetText(m_statsText);
}

// Renders the newest decoded frame ("-vf setpts=0": no timestamps, displayed at the next vsync).
bool wp81DxVidPlayerMain::Render()
{
	m_deviceResources->Lock();

	if (!m_playing)
	{
		m_menuRenderer->Render();
		m_deviceResources->Unlock();
		return true;
	}

	DecodedFrame frame;
	if (m_mailbox.Take(frame))
	{
		if (m_videoRenderer->Convert(frame))
		{
			LONGLONG delay = Qpc() - frame.receivedQpc;
			AcquireSRWLockExclusive(&m_statsLock);
			m_stats.shown++;
			m_stats.screenSum += delay;
			if (delay > m_stats.screenMax) m_stats.screenMax = delay;
			ReleaseSRWLockExclusive(&m_statsLock);
		}
		else if (m_lastError.empty())
		{
			m_lastError = "Video processor: see log.txt";
			UpdateStatusText();
		}
		frame = DecodedFrame();	// the surface goes back to the decoder
	}

	m_videoRenderer->Render();
	// Without any picture, it tells why.
	if (m_showStatus || !m_lastError.empty() || !m_videoRenderer->HasFrame())
	{
		m_statusRenderer->Render();
	}

	m_deviceResources->Unlock();
	return true;
}

void wp81DxVidPlayerMain::OnDeviceLost()
{
	DX::Log("Device lost");
	m_videoRenderer->ReleaseDeviceDependentResources();
	m_statusRenderer->ReleaseDeviceDependentResources();
	m_menuRenderer->ReleaseDeviceDependentResources();
}

void wp81DxVidPlayerMain::OnDeviceRestored()
{
	// The decoder keeps the old device: not handled (rare on the phone).
	m_videoRenderer->CreateDeviceDependentResources();
	m_statusRenderer->CreateDeviceDependentResources();
	m_menuRenderer->CreateDeviceDependentResources();
	CreateWindowSizeDependentResources();
}
