#include "GoogleToken.h"

#include "Http.h"
#include "../Common/DirectXHelper.h"
#include "../cJSON/cJSON.h"

#include <stdio.h>
#include <windows.security.cryptography.h>
#include <windows.security.cryptography.core.h>

using namespace wp81DxVidPlayer;
using namespace Microsoft::WRL;
using namespace Microsoft::WRL::Wrappers;
using namespace ABI::Windows::Security::Cryptography;
using namespace ABI::Windows::Security::Cryptography::Core;
using ABI::Windows::Storage::Streams::IBuffer;

namespace
{
	const wchar_t* const TOKEN_URL = L"https://oauth2.googleapis.com/token";
	const wchar_t* const CLOCK_URL = L"https://storage.googleapis.com/";
	const char* const SCOPE = "https://www.googleapis.com/auth/devstorage.read_only";

	std::string Base64ToUrl(const std::string& s)
	{
		std::string out;
		for (char c : s)
		{
			if (c == '=') break;
			out += c == '+' ? '-' : c == '/' ? '_' : c;
		}
		return out;
	}

	HRESULT ToBuffer(ICryptographicBufferStatics* crypto, const std::string& data, ComPtr<IBuffer>& buffer)
	{
		return crypto->CreateFromByteArray((UINT32)data.size(), (BYTE*)data.data(), &buffer);
	}

	HRESULT ToBase64Url(ICryptographicBufferStatics* crypto, IBuffer* buffer, std::string& out)
	{
		HString text;
		HRESULT hr = crypto->EncodeToBase64String(buffer, text.GetAddressOf());
		if (FAILED(hr)) return hr;
		UINT32 length = 0;
		const wchar_t* p = WindowsGetStringRawBuffer(text.Get(), &length);
		out = Base64ToUrl(std::string(p, p + length));
		return S_OK;
	}

	HRESULT Base64Url(const std::string& data, std::string& out)
	{
		ComPtr<ICryptographicBufferStatics> crypto;
		ComPtr<IBuffer> buffer;
		HRESULT hr = ABI::Windows::Foundation::GetActivationFactory(
			HStringReference(RuntimeClass_Windows_Security_Cryptography_CryptographicBuffer).Get(), &crypto);
		if (SUCCEEDED(hr)) hr = ToBuffer(crypto.Get(), data, buffer);
		if (SUCCEEDED(hr)) hr = ToBase64Url(crypto.Get(), buffer.Get(), out);
		return hr;
	}
}

HRESULT wp81DxVidPlayer::SignRs256(const std::string& pem, const std::string& input, std::string& signature)
{
	// The base64 text between the BEGIN and END lines, without the line ends
	static const char BEGIN[] = "-----BEGIN PRIVATE KEY-----";
	size_t begin = pem.find(BEGIN), end = pem.find("-----END PRIVATE KEY-----");
	if (begin == std::string::npos || end == std::string::npos || end < begin) return E_INVALIDARG;
	std::wstring base64;
	for (size_t i = begin + sizeof(BEGIN) - 1; i < end; i++)
	{
		if (pem[i] > ' ') base64 += (wchar_t)pem[i];
	}

	ComPtr<ICryptographicBufferStatics> crypto;
	ComPtr<IAsymmetricAlgorithmNamesStatics> names;
	ComPtr<IAsymmetricKeyAlgorithmProviderStatics> providers;
	ComPtr<ICryptographicEngineStatics> engine;
	ComPtr<IAsymmetricKeyAlgorithmProvider> provider;
	ComPtr<ICryptographicKey> key;
	ComPtr<IBuffer> keyData, data, signed_;
	HString name;

	HRESULT hr = ABI::Windows::Foundation::GetActivationFactory(
		HStringReference(RuntimeClass_Windows_Security_Cryptography_CryptographicBuffer).Get(), &crypto);
	if (SUCCEEDED(hr)) hr = ABI::Windows::Foundation::GetActivationFactory(
		HStringReference(RuntimeClass_Windows_Security_Cryptography_Core_AsymmetricAlgorithmNames).Get(), &names);
	if (SUCCEEDED(hr)) hr = ABI::Windows::Foundation::GetActivationFactory(
		HStringReference(RuntimeClass_Windows_Security_Cryptography_Core_AsymmetricKeyAlgorithmProvider).Get(), &providers);
	if (SUCCEEDED(hr)) hr = ABI::Windows::Foundation::GetActivationFactory(
		HStringReference(RuntimeClass_Windows_Security_Cryptography_Core_CryptographicEngine).Get(), &engine);

	if (SUCCEEDED(hr)) hr = names->get_RsaSignPkcs1Sha256(name.GetAddressOf());
	if (SUCCEEDED(hr)) hr = providers->OpenAlgorithm(name.Get(), &provider);
	if (SUCCEEDED(hr)) hr = crypto->DecodeFromBase64String(HStringReference(base64.c_str(), (unsigned)base64.size()).Get(), &keyData);
	if (SUCCEEDED(hr)) hr = provider->ImportDefaultPrivateKeyBlob(keyData.Get(), &key);	// PKCS#8
	if (SUCCEEDED(hr)) hr = ToBuffer(crypto.Get(), input, data);
	if (SUCCEEDED(hr)) hr = engine->Sign(key.Get(), data.Get(), &signed_);
	if (SUCCEEDED(hr)) hr = ToBase64Url(crypto.Get(), signed_.Get(), signature);
	return hr;
}

bool GoogleToken::LoadKey(const std::wstring& path)
{
	std::string text;
	if (!DX::ReadTextFile(path, text))
	{
		DX::Log("GoogleToken: cannot open the key file (error %u)", (unsigned)GetLastError());
		return false;
	}
	cJSON* key = cJSON_Parse(text.c_str());
	const char* email = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(key, "client_email"));
	const char* pem = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(key, "private_key"));
	bool ok = email && pem;
	if (ok)
	{
		m_email = email;
		m_pem = pem;
	}
	else
	{
		DX::Log("GoogleToken: not a service account key");
	}
	cJSON_Delete(key);
	return ok;
}

bool GoogleToken::Get(HANDLE cancel, std::wstring& token, std::wstring& error)
{
	if (!m_token.empty() && GetTickCount64() < m_expiryTick)
	{
		token = m_token;
		return true;
	}
	m_token.clear();

	// The clock of the phone may be wrong: the JWT is dated with the one of the server.
	HttpRequest clock;
	clock.method = L"HEAD";
	clock.url = CLOCK_URL;
	HttpResponse response;
	if (!HttpSend(clock, cancel, response))
	{
		DX::Log("GoogleToken: no answer from the server, 0x%08X", (unsigned)response.error);
		error = L"No internet access";
		return false;
	}
	LONGLONG now = ParseHttpDate(response.date);
	if (now == 0)
	{
		DX::Log("GoogleToken: no date in the answer (HTTP %u)", (unsigned)response.status);
		error = L"Unexpected answer from Google";
		return false;
	}

	char claims[512];
	_snprintf_s(claims, sizeof(claims), _TRUNCATE,
		"{\"iss\":\"%s\",\"scope\":\"%s\",\"aud\":\"https://oauth2.googleapis.com/token\",\"iat\":%lld,\"exp\":%lld}",
		m_email.c_str(), SCOPE, now - 30, now + 3600 - 30);
	std::string header, payload, signature;
	HRESULT hr = Base64Url("{\"alg\":\"RS256\",\"typ\":\"JWT\"}", header);
	if (SUCCEEDED(hr)) hr = Base64Url(claims, payload);
	if (SUCCEEDED(hr)) hr = SignRs256(m_pem, header + "." + payload, signature);
	if (FAILED(hr))
	{
		DX::Log("GoogleToken: signing failed, 0x%08X", (unsigned)hr);
		error = L"The key of the service account is not usable";
		return false;
	}

	HttpRequest request;
	request.method = L"POST";
	request.url = TOKEN_URL;
	request.contentType = L"application/x-www-form-urlencoded";
	request.body = "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Ajwt-bearer&assertion=" + header + "." + payload + "." + signature;
	if (!HttpSend(request, cancel, response))
	{
		DX::Log("GoogleToken: token request failed, 0x%08X", (unsigned)response.error);
		error = L"No internet access";
		return false;
	}
	cJSON* json = cJSON_Parse(response.Text().c_str());
	const char* value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "access_token"));
	cJSON* expires = cJSON_GetObjectItemCaseSensitive(json, "expires_in");
	bool ok = response.status == 200 && value;
	if (ok)
	{
		int lifetime = cJSON_IsNumber(expires) ? expires->valueint : 3600;
		m_token = std::wstring(value, value + strlen(value));
		m_expiryTick = GetTickCount64() + (ULONGLONG)(lifetime > 600 ? lifetime - 300 : lifetime / 2) * 1000;
		token = m_token;
		DX::Log("GoogleToken: new token, valid %d s", lifetime);
	}
	else
	{
		DX::Log("GoogleToken: refused, HTTP %u: %.200s", (unsigned)response.status, value ? "" : response.Text().c_str());
		error = L"Google refused the key of the service account";
	}
	cJSON_Delete(json);
	return ok;
}
