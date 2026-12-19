// winsock2.h must come before windows.h (included by pch.h).
#include <winsock2.h>
#include <ws2tcpip.h>

#include "NetStream.h"
#include <stdio.h>
#include "../Common/DirectXHelper.h"

using namespace wp81DxVidPlayer;

namespace
{
	const DWORD RETRY_DELAY_MS = 2000;
	const DWORD POLL_MS = 50;			// check of m_stop; data is read as soon as it arrives
	const int RECV_BUFFER_SIZE = 64 * 1024;
}

NetStream::NetStream() :
	m_thread(nullptr),
	m_port(0),
	m_stop(true),
	m_state(Stopped),
	m_bytes(0),
	m_wsaStarted(false)
{
	m_ip[0] = 0;
	m_wake = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS);

	WSADATA wsa;
	int err = WSAStartup(MAKEWORD(2, 2), &wsa);
	m_wsaStarted = (err == 0);
	if (err != 0)
	{
		DX::Log("NetStream: WSAStartup error %d", err);
	}
}

NetStream::~NetStream()
{
	Stop();
	if (m_wake) CloseHandle(m_wake);
	if (m_wsaStarted) WSACleanup();
}

void NetStream::Start(const char* ip, unsigned short port, DataCallback onData, StateCallback onState)
{
	Stop();
	strncpy_s(m_ip, sizeof(m_ip), ip, _TRUNCATE);
	m_port = port;
	m_onData = onData;
	m_onState = onState;
	m_stop = false;
	ResetEvent(m_wake);
	m_thread = CreateThread(nullptr, 0, &NetStream::ThreadProc, this, 0, nullptr);
	if (m_thread == nullptr)
	{
		DX::Log("NetStream: CreateThread error %u", (unsigned)GetLastError());
	}
}

DWORD WINAPI NetStream::ThreadProc(void* context)
{
	static_cast<NetStream*>(context)->Run();
	return 0;
}

void NetStream::Stop()
{
	if (m_thread == nullptr) return;

	m_stop = true;
	SetEvent(m_wake);
	// The thread sees m_stop within POLL_MS. Its socket isn't closed from here: closing it during its recv() or connect()
	// raises an invalid handle exception (0xC0000008) on the phone, which ends the application.
	WaitForSingleObjectEx(m_thread, INFINITE, FALSE);
	CloseHandle(m_thread);
	m_thread = nullptr;
	SetState(Stopped);
}

void NetStream::SetState(State state)
{
	if (m_state == state) return;
	m_state = state;
	if (m_onState) m_onState(state);
}

// Waits until the socket is readable (or connected), checking m_stop. Returns false on stop, or when the connection failed.
static bool WaitSocket(SOCKET s, bool forConnect, const volatile bool& stop)
{
	while (!stop)
	{
		fd_set ready, failed;
		FD_ZERO(&ready);
		FD_ZERO(&failed);
		FD_SET(s, &ready);
		FD_SET(s, &failed);
		timeval timeout = { 0, (long)POLL_MS * 1000 };
		int n = select(0, forConnect ? nullptr : &ready, forConnect ? &ready : nullptr, forConnect ? &failed : nullptr, &timeout);
		if (n < 0) return false;
		if (n > 0) return FD_ISSET(s, &ready) != 0;
	}
	return false;
}

void NetStream::Stream(UINT_PTR socket, std::vector<uint8_t>& buffer)
{
	SOCKET s = (SOCKET)socket;
	BOOL noDelay = TRUE;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&noDelay, sizeof(noDelay));
	u_long nonBlocking = 1;
	ioctlsocket(s, FIONBIO, &nonBlocking);

	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(m_port);
	// inet_pton is hidden by the phone partition of ws2tcpip.h.
	unsigned a = 0, b = 0, c = 0, d = 0;
	sscanf_s(m_ip, "%u.%u.%u.%u", &a, &b, &c, &d);
	addr.sin_addr.s_addr = htonl((a << 24) | (b << 16) | (c << 8) | d);

	if (connect(s, (sockaddr*)&addr, sizeof(addr)) != 0 && (WSAGetLastError() != WSAEWOULDBLOCK || !WaitSocket(s, true, m_stop)))
	{
		int error = 0, size = sizeof(error);
		getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&error, &size);
		if (!m_stop) DX::Log("NetStream: connect() error %d", error);
		return;
	}
	DX::Log("NetStream: connected to %s:%u", m_ip, (unsigned)m_port);
	SetState(Connected);
	while (WaitSocket(s, false, m_stop))
	{
		int n = recv(s, (char*)buffer.data(), (int)buffer.size(), 0);
		if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) continue;
		if (n <= 0)
		{
			DX::Log("NetStream: connection closed (recv=%d, error %d)", n, n < 0 ? WSAGetLastError() : 0);
			break;
		}
		m_bytes += n;
		m_onData(buffer.data(), (size_t)n);
	}
	shutdown(s, SD_BOTH);
}

void NetStream::Run()
{
	DX::Log("NetStream: thread started, camera %s:%u", m_ip, (unsigned)m_port);
	std::vector<uint8_t> buffer(RECV_BUFFER_SIZE);

	while (!m_stop)
	{
		SetState(Connecting);
		SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (s == INVALID_SOCKET)
		{
			DX::Log("NetStream: socket() error %d", WSAGetLastError());
		}
		else
		{
			Stream(s, buffer);
			closesocket(s);
		}
		if (m_stop) break;
		SetState(WaitingRetry);
		WaitForSingleObjectEx(m_wake, RETRY_DELAY_MS, FALSE);
	}
	DX::Log("NetStream: thread stopped");
}
