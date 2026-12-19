#pragma once

// TCP client thread: connects to the server, passes the received bytes to a callback, and reconnects
// every 2 s when the connection fails or ends (the camera restarts, the Wi-Fi comes back).
// The client sends nothing, so the camera selects its raw H.264 stream (after 500 ms).

#include "../pch.h"

#include <functional>

namespace wp81DxVidPlayer
{
	class NetStream
	{
	public:
		enum State { Stopped, Connecting, Connected, WaitingRetry };

		// Called on the network thread.
		typedef std::function<void(const uint8_t* data, size_t size)> DataCallback;
		typedef std::function<void(State state)> StateCallback;

		NetStream();
		~NetStream();

		void Start(const char* ip, unsigned short port, DataCallback onData, StateCallback onState);
		// Closes the connection and waits for the thread (Suspending, exit).
		void Stop();

		State GetState() const { return m_state; }
		LONGLONG BytesReceived() const { return m_bytes; }

	private:
		void Run();
		// Connects and reads until the end of the connection, or Stop().
		void Stream(UINT_PTR socket, std::vector<uint8_t>& buffer);
		static DWORD WINAPI ThreadProc(void* context);
		void SetState(State state);

		HANDLE			m_thread;	// CreateThread (std::thread needs concrt.h, which needs C++ exceptions)
		DataCallback	m_onData;
		StateCallback	m_onState;
		char			m_ip[32];
		unsigned short	m_port;
		volatile bool	m_stop;
		volatile State	m_state;
		volatile LONGLONG m_bytes;
		HANDLE			m_wake;		// interrupts the wait between two connection attempts
		bool			m_wsaStarted;
	};
}
