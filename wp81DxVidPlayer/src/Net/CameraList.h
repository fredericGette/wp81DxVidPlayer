#pragma once

// The cameras: the phones having thumbnails in cameras/<id>/thumbs/ in the bucket, with the address and the
// state of their last report (devices/<id>.json) and their last thumbnail. Read by a thread every minute, and saved in LocalState:
// the last known list is there at once, also without internet.
// Never connects to a camera: a connection to its port interrupts its recording.

#include "../pch.h"
#include "GoogleToken.h"

namespace wp81DxVidPlayer
{
	struct CameraInfo
	{
		std::string	id;
		std::string	ip;			// "" without any report
		std::string	command;	// active command of wp81Agent: "camera", or "" when idle
		std::string	status;
		LONGLONG	reported;	// Unix time of the last report, 0 if unknown
		std::string	thumbStem;	// "YYYYMMDD-HHMMSS", local time of the phone
		std::shared_ptr<std::vector<uint8_t>> thumb;	// JPEG, never modified once there

		CameraInfo() : reported(0) {}
		bool IsCamera() const { return command == "camera" && !ip.empty(); }	// its port should be open
	};

	struct CameraListSnapshot
	{
		std::vector<CameraInfo>	cameras;	// by name
		std::wstring			error;		// of the last update, "" if it succeeded
		bool					loading;
		LONGLONG				clockOffset;	// server - phone, seconds

		CameraListSnapshot() : loading(false), clockOffset(0) {}
	};

	class CameraList
	{
	public:
		CameraList();
		~CameraList();

		void Start();	// updates now, then every minute
		void Stop();	// interrupts the update and waits for the thread
		void Refresh();

		// Changes each time the list changes.
		LONG Version() const { return m_version; }
		CameraListSnapshot Get();

	private:
		static DWORD WINAPI ThreadProc(void* context);
		void Run();
		bool Update(std::wstring& error);
		DWORD Request(const std::string& path, std::vector<uint8_t>& body, std::wstring& error);
		bool LastThumb(const CameraInfo* known, const std::string& id, std::string& stem, std::wstring& error);
		void Publish(const std::vector<CameraInfo>* cameras, const std::wstring& error, bool loading);
		void Load();
		void Save(const std::vector<CameraInfo>& cameras);

		std::wstring		m_folder;
		GoogleToken			m_token;
		std::string			m_bucket;		// thread; "" until bucket.txt is read
		HANDLE				m_thread;
		HANDLE				m_stopEvent;
		HANDLE				m_refreshEvent;
		volatile LONG		m_version;
		LONGLONG			m_clockOffset;	// thread
		SRWLOCK				m_lock;			// m_snapshot
		CameraListSnapshot	m_snapshot;
	};
}
