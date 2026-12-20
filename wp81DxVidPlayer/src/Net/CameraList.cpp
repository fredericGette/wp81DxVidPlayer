#include "CameraList.h"

#include "Http.h"
#include "../Common/DirectXHelper.h"
#include "../cJSON/cJSON.h"

#include <algorithm>
#include <stdio.h>

using namespace wp81DxVidPlayer;

namespace
{
	const char* const API = "https://storage.googleapis.com/storage/v1/b/";	// + "<bucket>/o"
	const wchar_t* const KEY_FILE = L"\\key.json";
	const wchar_t* const BUCKET_FILE = L"\\bucket.txt";
	const wchar_t* const LIST_FILE = L"\\cameras.json";
	const DWORD REFRESH_MS = 60 * 1000;
	const DWORD RETRY_MS = 15 * 1000;

	std::string UrlEncode(const std::string& s)
	{
		std::string out;
		for (unsigned char c : s)
		{
			if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
			{
				out += (char)c;
			}
			else
			{
				char hex[4];
				_snprintf_s(hex, sizeof(hex), _TRUNCATE, "%%%02X", c);
				out += hex;
			}
		}
		return out;
	}

	// The names are used in file names and in requests.
	bool IsId(const std::string& s)
	{
		if (s.empty() || s.size() > 64) return false;
		for (char c : s)
		{
			if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
		}
		return true;
	}

	// The bucket name in the text of bucket.txt, without the spaces and line ends around it. "" if it isn't a valid name.
	std::string BucketName(const std::string& text)
	{
		const char* const SPACES = " \t\r\n";
		size_t first = text.find_first_not_of(SPACES);
		if (first == std::string::npos) return "";
		std::string s = text.substr(first, text.find_last_not_of(SPACES) - first + 1);
		for (char c : s)
		{
			if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return "";
		}
		return s;
	}

	bool IsStem(const std::string& s)
	{
		if (s.size() != 15 || s[8] != '-') return false;
		for (size_t i = 0; i < s.size(); i++)
		{
			if (i != 8 && (s[i] < '0' || s[i] > '9')) return false;
		}
		return true;
	}

	std::string Text(const cJSON* json, const char* name)
	{
		const char* s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, name));
		return s ? s : "";
	}

	cJSON* Parse(const std::vector<uint8_t>& body)
	{
		return cJSON_Parse(std::string(body.begin(), body.end()).c_str());
	}

	LONGLONG PhoneClock()
	{
		FILETIME ft;
		GetSystemTimeAsFileTime(&ft);
		return FileTimeToUnix(ft);
	}

	std::wstring ThumbFile(const std::wstring& folder, const std::string& id)
	{
		return folder + L"\\thumb-" + std::wstring(id.begin(), id.end()) + L".jpg";
	}
}

CameraList::CameraList() :
	m_folder(DX::LocalFolderPath()),
	m_thread(nullptr),
	m_stopEvent(CreateEventEx(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS)),
	m_refreshEvent(CreateEventEx(nullptr, nullptr, 0, EVENT_ALL_ACCESS)),
	m_version(0),
	m_clockOffset(0)
{
	InitializeSRWLock(&m_lock);
	Load();
}

CameraList::~CameraList()
{
	Stop();
	if (m_stopEvent) CloseHandle(m_stopEvent);
	if (m_refreshEvent) CloseHandle(m_refreshEvent);
}

void CameraList::Start()
{
	if (m_thread) return;
	ResetEvent(m_stopEvent);
	Publish(nullptr, L"", true);
	m_thread = CreateThread(nullptr, 0, &CameraList::ThreadProc, this, 0, nullptr);
	if (m_thread == nullptr) DX::Log("CameraList: CreateThread error %u", (unsigned)GetLastError());
}

void CameraList::Stop()
{
	if (m_thread == nullptr) return;
	SetEvent(m_stopEvent);
	WaitForSingleObjectEx(m_thread, INFINITE, FALSE);
	CloseHandle(m_thread);
	m_thread = nullptr;
}

void CameraList::Refresh()
{
	SetEvent(m_refreshEvent);
}

CameraListSnapshot CameraList::Get()
{
	AcquireSRWLockShared(&m_lock);
	CameraListSnapshot copy = m_snapshot;
	ReleaseSRWLockShared(&m_lock);
	return copy;
}

// cameras: nullptr to keep the list
void CameraList::Publish(const std::vector<CameraInfo>* cameras, const std::wstring& error, bool loading)
{
	AcquireSRWLockExclusive(&m_lock);
	if (cameras) m_snapshot.cameras = *cameras;
	m_snapshot.error = error;
	m_snapshot.loading = loading;
	m_snapshot.clockOffset = m_clockOffset;
	ReleaseSRWLockExclusive(&m_lock);
	InterlockedIncrement(&m_version);
}

DWORD WINAPI CameraList::ThreadProc(void* context)
{
	Microsoft::WRL::Wrappers::RoInitializeWrapper ro(RO_INIT_MULTITHREADED);
	static_cast<CameraList*>(context)->Run();
	return 0;
}

void CameraList::Run()
{
	std::wstring lastError = L"?";
	for (;;)
	{
		std::wstring error;
		bool ok = Update(error);
		if (WaitForSingleObjectEx(m_stopEvent, 0, FALSE) == WAIT_OBJECT_0) return;
		Publish(nullptr, error, false);
		if (error != lastError) DX::Log("CameraList: %S", ok ? L"updated" : error.c_str());
		lastError = error;

		HANDLE handles[2] = { m_stopEvent, m_refreshEvent };
		DWORD wait = WaitForMultipleObjectsEx(2, handles, FALSE, ok ? REFRESH_MS : RETRY_MS, FALSE);
		if (wait == WAIT_OBJECT_0) return;
		if (wait == WAIT_OBJECT_0 + 1) Publish(nullptr, L"", true);
	}
}

// GET of the JSON API: path = "?query" or "/object?query". Returns the HTTP status, 0 without any answer; error unless 200.
DWORD CameraList::Request(const std::string& path, std::vector<uint8_t>& body, std::wstring& error)
{
	HttpResponse response;
	for (int attempt = 0; attempt < 2; attempt++)
	{
		std::wstring token;
		if (!m_token.Get(m_stopEvent, token, error)) return 0;
		HttpRequest request;
		request.method = L"GET";
		std::string url = API + m_bucket + "/o" + path;
		request.url = std::wstring(url.begin(), url.end());
		request.authorization = L"Bearer " + token;
		if (!HttpSend(request, m_stopEvent, response))
		{
			error = L"No internet access";
			return 0;
		}
		LONGLONG now = ParseHttpDate(response.date);
		if (now) m_clockOffset = now - PhoneClock();
		if (response.status != 401) break;
		m_token.Forget();	// expired or revoked: once more with a new one
	}
	body.swap(response.body);
	if (response.status != 200)
	{
		wchar_t text[64];
		swprintf_s(text, L"The camera list can't be read (HTTP %u)", (unsigned)response.status);
		error = text;
	}
	return response.status;
}

// The last name of cameras/<id>/thumbs/. Starts at the one already known, if it is still there. "" if there is none.
bool CameraList::LastThumb(const CameraInfo* known, const std::string& id, std::string& stem, std::wstring& error)
{
	const std::string prefix = "cameras/" + id + "/thumbs/";
	std::string start = known ? known->thumbStem : "";
	for (;;)
	{
		stem.clear();
		std::string page;
		do
		{
			std::string query = "?fields=items(name),nextPageToken&prefix=" + UrlEncode(prefix);
			if (!start.empty()) query += "&startOffset=" + UrlEncode(prefix + start);
			if (!page.empty()) query += "&pageToken=" + UrlEncode(page);
			std::vector<uint8_t> body;
			if (Request(query, body, error) != 200) return false;
			cJSON* json = Parse(body);
			cJSON* item;
			cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(json, "items"))
			{
				std::string name = Text(item, "name");
				if (name.size() != prefix.size() + 19 || name.compare(prefix.size() + 15, 4, ".jpg") != 0) continue;
				std::string s = name.substr(prefix.size(), 15);
				if (IsStem(s) && s > stem) stem = s;
			}
			page = Text(json, "nextPageToken");
			cJSON_Delete(json);
		} while (!page.empty());
		if (!stem.empty() || start.empty()) return true;
		start.clear();	// the known one was deleted, without any newer: everything
	}
}

// Publishes each camera as soon as it is read. On error, what is known of the others stays.
bool CameraList::Update(std::wstring& error)
{
	// The key and the bucket name are copied to the phone apart from the application: looked for each time.
	if (!m_token.HasKey() && !m_token.LoadKey(m_folder + KEY_FILE))
	{
		error = L"No access key on this phone (key.json)";
		return false;
	}
	if (m_bucket.empty())
	{
		std::string text;
		if (DX::ReadTextFile(m_folder + BUCKET_FILE, text)) m_bucket = BucketName(text);
		if (m_bucket.empty())
		{
			error = L"No bucket name on this phone (bucket.txt)";
			return false;
		}
	}

	std::vector<uint8_t> body;
	if (Request("?fields=prefixes&delimiter=%2F&prefix=cameras%2F", body, error) != 200) return false;
	std::vector<std::string> ids;
	cJSON* json = Parse(body);
	bool valid = cJSON_IsObject(json) != 0;
	cJSON* item;
	cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(json, "prefixes"))
	{
		std::string s = item->valuestring ? item->valuestring : "";	// "cameras/<id>/"
		if (s.size() > 9 && IsId(s.substr(8, s.size() - 9))) ids.push_back(s.substr(8, s.size() - 9));
	}
	cJSON_Delete(json);
	if (!valid)
	{
		error = L"Unexpected answer from Google";
		return false;
	}

	// When the reports were written, in the time of the server
	if (Request("?fields=items(name,updated)&prefix=devices%2F", body, error) != 200) return false;
	std::vector<std::pair<std::string, LONGLONG>> reports;
	json = Parse(body);
	cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(json, "items"))
	{
		reports.push_back(std::make_pair(Text(item, "name"), ParseIsoDate(Text(item, "updated"))));
	}
	cJSON_Delete(json);

	std::vector<CameraInfo> cameras = Get().cameras;
	for (const std::string& id : ids)
	{
		auto it = std::find_if(cameras.begin(), cameras.end(), [&](const CameraInfo& c) { return c.id == id; });
		const CameraInfo* known = it != cameras.end() ? &*it : nullptr;
		CameraInfo camera;
		if (known) camera = *known;
		camera.id = id;

		std::string stem;
		if (!LastThumb(known, id, stem, error)) return false;
		if (stem.empty())
		{
			// Has never recorded, or all its files are too old: not in the list
			if (it != cameras.end()) cameras.erase(it);
			continue;
		}

		const std::string reportName = "devices/" + id + ".json";
		auto report = std::find_if(reports.begin(), reports.end(), [&](const std::pair<std::string, LONGLONG>& r) { return r.first == reportName; });
		if (report == reports.end())
		{
			camera.ip = camera.command = camera.status = "";
			camera.reported = 0;
		}
		else if (report->second != camera.reported || camera.reported == 0)
		{
			DWORD status = Request("/" + UrlEncode(reportName) + "?alt=media", body, error);
			if (status != 200 && status != 404) return false;
			json = status == 200 ? Parse(body) : nullptr;
			camera.ip = Text(json, "ip");
			camera.status = Text(json, "status");
			camera.command = Text(cJSON_GetObjectItemCaseSensitive(json, "command"), "cmd");
			camera.reported = report->second;
			cJSON_Delete(json);
			error.clear();
		}

		// The previous thumbnail stays until the new one is there.
		if (stem != camera.thumbStem || !camera.thumb)
		{
			DWORD status = Request("/" + UrlEncode("cameras/" + id + "/thumbs/" + stem + ".jpg") + "?alt=media", body, error);
			if (status != 200 && status != 404) return false;
			if (status == 200 && !body.empty())
			{
				camera.thumb = std::make_shared<std::vector<uint8_t>>(body);
				camera.thumbStem = stem;
				if (!DX::WriteBinaryFile(ThumbFile(m_folder, id), body.data(), body.size()))
				{
					DX::Log("CameraList: thumbnail not saved, error %u", (unsigned)GetLastError());
				}
			}
			error.clear();
		}

		if (it != cameras.end()) *it = camera;
		else cameras.push_back(camera);
		std::sort(cameras.begin(), cameras.end(), [](const CameraInfo& a, const CameraInfo& b) { return _stricmp(a.id.c_str(), b.id.c_str()) < 0; });
		Publish(&cameras, L"", true);
	}

	// The ones that aren't in the bucket any more
	cameras.erase(std::remove_if(cameras.begin(), cameras.end(), [&](const CameraInfo& c)
	{
		return std::find(ids.begin(), ids.end(), c.id) == ids.end();
	}), cameras.end());
	Publish(&cameras, L"", false);
	Save(cameras);
	return true;
}

void CameraList::Save(const std::vector<CameraInfo>& cameras)
{
	cJSON* list = cJSON_CreateArray();
	for (const CameraInfo& c : cameras)
	{
		cJSON* json = cJSON_CreateObject();
		cJSON_AddStringToObject(json, "id", c.id.c_str());
		cJSON_AddStringToObject(json, "ip", c.ip.c_str());
		cJSON_AddStringToObject(json, "command", c.command.c_str());
		cJSON_AddStringToObject(json, "status", c.status.c_str());
		cJSON_AddNumberToObject(json, "reported", (double)c.reported);
		cJSON_AddStringToObject(json, "thumb", c.thumbStem.c_str());
		cJSON_AddItemToArray(list, json);
	}
	char* text = cJSON_PrintUnformatted(list);
	if (text && !DX::WriteBinaryFile(m_folder + LIST_FILE, text, strlen(text)))
	{
		DX::Log("CameraList: list not saved, error %u", (unsigned)GetLastError());
	}
	cJSON_free(text);
	cJSON_Delete(list);
}

void CameraList::Load()
{
	std::string text;
	if (!DX::ReadTextFile(m_folder + LIST_FILE, text)) return;
	cJSON* list = cJSON_Parse(text.c_str());
	cJSON* json;
	cJSON_ArrayForEach(json, list)
	{
		CameraInfo c;
		c.id = Text(json, "id");
		if (!IsId(c.id)) continue;
		c.ip = Text(json, "ip");
		c.command = Text(json, "command");
		c.status = Text(json, "status");
		cJSON* reported = cJSON_GetObjectItemCaseSensitive(json, "reported");
		if (cJSON_IsNumber(reported)) c.reported = (LONGLONG)reported->valuedouble;
		c.thumbStem = Text(json, "thumb");
		std::string jpeg;
		if (IsStem(c.thumbStem) && DX::ReadTextFile(ThumbFile(m_folder, c.id), jpeg) && !jpeg.empty())
		{
			c.thumb = std::make_shared<std::vector<uint8_t>>(jpeg.begin(), jpeg.end());
		}
		else
		{
			c.thumbStem.clear();
		}
		m_snapshot.cameras.push_back(c);
	}
	cJSON_Delete(list);
	DX::Log("CameraList: %u saved cameras", (unsigned)m_snapshot.cameras.size());
}
