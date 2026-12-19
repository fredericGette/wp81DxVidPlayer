#pragma once

// OAuth 2.0 access token of a Google service account (signed JWT, as in wp81GoogleToken), with the WinRT cryptography:
// bcrypt isn't available to the applications.

#include "../pch.h"

namespace wp81DxVidPlayer
{
	// RS256 signature of the input, in base64url. pem: PKCS#8 private key ("-----BEGIN PRIVATE KEY-----").
	HRESULT SignRs256(const std::string& pem, const std::string& input, std::string& signature);

	class GoogleToken
	{
	public:
		GoogleToken() : m_expiryTick(0) {}

		// Reads the JSON key file of the service account.
		bool LoadKey(const std::wstring& path);
		bool HasKey() const { return !m_pem.empty(); }

		// The current token, or a new one. On failure, error is a short text for the screen.
		bool Get(HANDLE cancel, std::wstring& token, std::wstring& error);
		void Forget() { m_token.clear(); }

	private:
		std::string		m_email;
		std::string		m_pem;
		std::wstring	m_token;
		ULONGLONG		m_expiryTick;
	};
}
