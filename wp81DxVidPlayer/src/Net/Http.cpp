#include "Http.h"

#include <msxml6.h>
#include <stdio.h>

using namespace wp81DxVidPlayer;
using namespace Microsoft::WRL;

namespace
{
	// CLSID_FreeThreadedXMLHTTP60: msxml6.lib can't be used, its objects were compiled with /GL.
	const CLSID CLSID_XMLHTTP = { 0x88d96a09, 0xf192, 0x11d4, { 0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5 } };

	const DWORD TIMEOUT_MS = 20000;			// without any progress
	const DWORD TOTAL_TIMEOUT_MS = 60000;
	const size_t MAX_BODY = 4 * 1024 * 1024;

	// The body of a POST.
	class BodyStream : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ISequentialStream>
	{
	public:
		BodyStream(const std::string& data) : m_data(data), m_position(0) {}

		IFACEMETHODIMP Read(void* buffer, ULONG size, ULONG* read) override
		{
			size_t left = m_data.size() - m_position;
			ULONG n = left < size ? (ULONG)left : size;
			memcpy(buffer, m_data.data() + m_position, n);
			m_position += n;
			if (read) *read = n;
			return n < size ? S_FALSE : S_OK;
		}
		IFACEMETHODIMP Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }

	private:
		std::string	m_data;
		size_t		m_position;
	};

	// Receives the response. Owns it, because callbacks may still run after a cancelled or timed out request.
	class ResponseCallback : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IXMLHTTPRequest2Callback>
	{
	public:
		ResponseCallback() : m_done(CreateEventEx(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS)) {}
		~ResponseCallback() { if (m_done) CloseHandle(m_done); }

		IFACEMETHODIMP OnRedirect(IXMLHTTPRequest2*, const WCHAR*) override { return S_OK; }

		IFACEMETHODIMP OnHeadersAvailable(IXMLHTTPRequest2* xhr, DWORD status, const WCHAR*) override
		{
			m_status = status;
			WCHAR* date = nullptr;
			if (xhr && SUCCEEDED(xhr->GetResponseHeader(L"Date", &date)) && date)
			{
				m_response.date = date;
				CoTaskMemFree(date);
			}
			return S_OK;
		}

		IFACEMETHODIMP OnDataAvailable(IXMLHTTPRequest2*, ISequentialStream*) override { return S_OK; }	// read at the end

		IFACEMETHODIMP OnResponseReceived(IXMLHTTPRequest2*, ISequentialStream* stream) override
		{
			HRESULT hr = S_OK;
			uint8_t chunk[4096];
			ULONG read = 0;
			while (stream && SUCCEEDED(hr = stream->Read(chunk, sizeof(chunk), &read)) && read > 0)
			{
				if (m_response.body.size() + read > MAX_BODY)
				{
					hr = E_OUTOFMEMORY;
					break;
				}
				m_response.body.insert(m_response.body.end(), chunk, chunk + read);
			}
			if (SUCCEEDED(hr)) m_response.status = m_status;
			else m_response.error = hr;
			SetEvent(m_done);
			return S_OK;
		}

		IFACEMETHODIMP OnError(IXMLHTTPRequest2*, HRESULT error) override
		{
			m_response.error = error;
			SetEvent(m_done);
			return S_OK;
		}

		HANDLE Done() const { return m_done; }
		HttpResponse& Response() { return m_response; }	// once Done() is set

	private:
		HANDLE			m_done;
		DWORD			m_status = 0;
		HttpResponse	m_response;
	};
}

bool wp81DxVidPlayer::HttpSend(const HttpRequest& request, HANDLE cancel, HttpResponse& response)
{
	response = HttpResponse();

	ComPtr<IXMLHTTPRequest2> xhr;
	ComPtr<ResponseCallback> callback = Make<ResponseCallback>();
	HRESULT hr = callback && callback->Done() ? S_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_XMLHTTP, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&xhr));
	if (SUCCEEDED(hr)) hr = xhr->Open(request.method.c_str(), request.url.c_str(), callback.Get(), nullptr, nullptr, nullptr, nullptr);
	if (SUCCEEDED(hr))
	{
		xhr->SetProperty(XHR_PROP_TIMEOUT, TIMEOUT_MS);
		xhr->SetProperty(XHR_PROP_NO_CRED_PROMPT, XHR_CRED_PROMPT_NONE);
		xhr->SetProperty(XHR_PROP_NO_AUTH, XHR_AUTH_NONE);
		xhr->SetProperty(XHR_PROP_NO_CACHE, TRUE);
		if (!request.authorization.empty()) hr = xhr->SetRequestHeader(L"Authorization", request.authorization.c_str());
		if (SUCCEEDED(hr) && !request.contentType.empty()) hr = xhr->SetRequestHeader(L"Content-Type", request.contentType.c_str());
	}
	if (SUCCEEDED(hr))
	{
		ComPtr<BodyStream> body;
		if (!request.body.empty()) body = Make<BodyStream>(request.body);
		hr = xhr->Send(body.Get(), request.body.size());
	}
	if (FAILED(hr))
	{
		response.error = hr;
		return false;
	}

	HANDLE handles[2] = { callback->Done(), cancel };
	DWORD wait = WaitForMultipleObjectsEx(cancel ? 2 : 1, handles, FALSE, TOTAL_TIMEOUT_MS, FALSE);
	if (wait != WAIT_OBJECT_0)
	{
		xhr->Abort();
		response.error = wait == WAIT_TIMEOUT ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : E_ABORT;
		return false;
	}
	response = callback->Response();
	return response.status != 0;
}

LONGLONG wp81DxVidPlayer::FileTimeToUnix(const FILETIME& time)
{
	return (LONGLONG)((((ULONGLONG)time.dwHighDateTime << 32) | time.dwLowDateTime) / 10000000ULL) - 11644473600LL;
}

static LONGLONG ToUnix(unsigned year, unsigned month, unsigned day, unsigned hour, unsigned minute, unsigned second)
{
	SYSTEMTIME t = {};
	t.wYear = (WORD)year;
	t.wMonth = (WORD)month;
	t.wDay = (WORD)day;
	t.wHour = (WORD)hour;
	t.wMinute = (WORD)minute;
	t.wSecond = (WORD)second;
	FILETIME ft;
	return SystemTimeToFileTime(&t, &ft) ? wp81DxVidPlayer::FileTimeToUnix(ft) : 0;
}

LONGLONG wp81DxVidPlayer::ParseHttpDate(const std::wstring& date)
{
	static const wchar_t MONTHS[] = L"JanFebMarAprMayJunJulAugSepOctNovDec";
	unsigned day = 0, year = 0, hour = 0, minute = 0, second = 0;
	wchar_t month[4] = L"";
	size_t comma = date.find(L',');
	if (comma == std::wstring::npos ||
		swscanf_s(date.c_str() + comma + 1, L" %u %3s %u %u:%u:%u", &day, month, (unsigned)_countof(month), &year, &hour, &minute, &second) != 6)
	{
		return 0;
	}
	const wchar_t* m = wcsstr(MONTHS, month);
	if (m == nullptr || wcslen(month) != 3) return 0;
	return ToUnix(year, (unsigned)(m - MONTHS) / 3 + 1, day, hour, minute, second);
}

LONGLONG wp81DxVidPlayer::ParseIsoDate(const std::string& date)
{
	unsigned year, month, day, hour, minute, second;
	if (sscanf_s(date.c_str(), "%u-%u-%uT%u:%u:%u", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
	return ToUnix(year, month, day, hour, minute, second);
}
