#pragma once

// HTTPS requests with IXMLHTTPRequest2, the HTTP client available in the AppContainer. Synchronous: for a worker thread.

#include "../pch.h"

namespace wp81DxVidPlayer
{
	struct HttpRequest
	{
		std::wstring	method;			// "GET", "POST"
		std::wstring	url;			// already escaped
		std::wstring	authorization;	// "Authorization" header, none if empty
		std::wstring	contentType;	// of the body
		std::string		body;
	};

	struct HttpResponse
	{
		DWORD					status;	// HTTP status, 0 when no response was received
		HRESULT					error;	// when status == 0
		std::wstring			date;	// "Date" header: the clock of the server
		std::vector<uint8_t>	body;

		HttpResponse() : status(0), error(S_OK) {}
		std::string Text() const { return std::string(body.begin(), body.end()); }
	};

	// Returns true when a response was received, whatever its status. cancel: event interrupting the request.
	// COM must be initialized on the calling thread.
	bool HttpSend(const HttpRequest& request, HANDLE cancel, HttpResponse& response);

	// Dates -> Unix time, 0 if it isn't a date
	LONGLONG ParseHttpDate(const std::wstring& date);	// "Sat, 19 Dec 2026 12:34:56 GMT"
	LONGLONG ParseIsoDate(const std::string& date);		// "2026-12-19T12:34:56.789Z"
	LONGLONG FileTimeToUnix(const FILETIME& time);
}
