#include "update.h"

#include <cstdlib>
#include <map>
#include <memory>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <softpub.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <wintrust.h>

#include "../version.h"
#include "tools.h"

namespace mr {

namespace {

constexpr u64 kMaxResponse = 8 * 1024 * 1024;
constexpr u64 kMaxArchive = 1024ull * 1024 * 1024;
constexpr const wchar_t* kOldSuffix = L".mr-old";
constexpr const wchar_t* kStagingPrefix = L".mr-update-";

UpdateResult fail(UpdateError e, std::string detail = {}) { return UpdateResult{e, std::move(detail)}; }

// ---------- JSON: only what a GitHub answer needs ----------

struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<Json> items;
    std::map<std::string, Json> fields;

    const Json* get(const char* name) const {
        auto it = fields.find(name);
        return it == fields.end() ? nullptr : &it->second;
    }
    std::string str(const char* name) const {
        const Json* v = get(name);
        return v && v->kind == String ? v->text : std::string();
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : p_(s.data()), end_(s.data() + s.size()) {}

    bool parse(Json& out) {
        if (!value(out, 0)) return false;
        skipSpace();
        return p_ == end_;
    }

private:
    void skipSpace() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\n' || *p_ == '\r' || *p_ == '\t')) ++p_;
    }

    bool literal(const char* word) {
        const size_t n = strlen(word);
        if (size_t(end_ - p_) < n || memcmp(p_, word, n) != 0) return false;
        p_ += n;
        return true;
    }

    static void appendUtf8(std::string& s, u32 c) {
        if (c < 0x80) {
            s += char(c);
        } else if (c < 0x800) {
            s += char(0xC0 | (c >> 6));
            s += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            s += char(0xE0 | (c >> 12));
            s += char(0x80 | ((c >> 6) & 0x3F));
            s += char(0x80 | (c & 0x3F));
        } else {
            s += char(0xF0 | (c >> 18));
            s += char(0x80 | ((c >> 12) & 0x3F));
            s += char(0x80 | ((c >> 6) & 0x3F));
            s += char(0x80 | (c & 0x3F));
        }
    }

    bool hex4(u32& out) {
        if (end_ - p_ < 4) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = p_[i];
            u32 d;
            if (c >= '0' && c <= '9') d = u32(c - '0');
            else if (c >= 'a' && c <= 'f') d = u32(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = u32(c - 'A' + 10);
            else return false;
            out = (out << 4) | d;
        }
        p_ += 4;
        return true;
    }

    bool string(std::string& out) {
        if (p_ >= end_ || *p_ != '"') return false;
        ++p_;
        while (p_ < end_) {
            const char c = *p_++;
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (p_ >= end_) return false;
            const char e = *p_++;
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    u32 c1 = 0;
                    if (!hex4(c1)) return false;
                    if (c1 >= 0xD800 && c1 < 0xDC00 && end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                        p_ += 2;
                        u32 c2 = 0;
                        if (!hex4(c2)) return false;
                        c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
                    }
                    appendUtf8(out, c1);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }

    bool value(Json& out, int depth) {
        if (depth > 32) return false;
        skipSpace();
        if (p_ >= end_) return false;
        switch (*p_) {
            case '{': {
                ++p_;
                out.kind = Json::Object;
                skipSpace();
                if (p_ < end_ && *p_ == '}') {
                    ++p_;
                    return true;
                }
                while (true) {
                    skipSpace();
                    std::string key;
                    if (!string(key)) return false;
                    skipSpace();
                    if (p_ >= end_ || *p_++ != ':') return false;
                    Json item;
                    if (!value(item, depth + 1)) return false;
                    out.fields[key] = std::move(item);
                    skipSpace();
                    if (p_ >= end_) return false;
                    const char c = *p_++;
                    if (c == '}') return true;
                    if (c != ',') return false;
                }
            }
            case '[': {
                ++p_;
                out.kind = Json::Array;
                skipSpace();
                if (p_ < end_ && *p_ == ']') {
                    ++p_;
                    return true;
                }
                while (true) {
                    Json item;
                    if (!value(item, depth + 1)) return false;
                    out.items.push_back(std::move(item));
                    skipSpace();
                    if (p_ >= end_) return false;
                    const char c = *p_++;
                    if (c == ']') return true;
                    if (c != ',') return false;
                }
            }
            case '"':
                out.kind = Json::String;
                return string(out.text);
            case 't':
                out.kind = Json::Bool;
                out.boolean = true;
                return literal("true");
            case 'f':
                out.kind = Json::Bool;
                return literal("false");
            case 'n':
                return literal("null");
            default: {
                // A number ends with a delimiter or with the end of the text, so a bounded copy keeps strtod inside the buffer.
                const char* start = p_;
                while (p_ < end_ && (isdigit(u8(*p_)) || *p_ == '-' || *p_ == '+' || *p_ == '.' || *p_ == 'e' || *p_ == 'E')) ++p_;
                if (p_ == start) return false;
                out.kind = Json::Number;
                out.number = strtod(std::string(start, p_).c_str(), nullptr);
                return true;
            }
        }
    }

    const char* p_;
    const char* end_;
};

// ---------- HTTP ----------

struct WinHttpHandle {
    HINTERNET h = nullptr;
    ~WinHttpHandle() {
        if (h) WinHttpCloseHandle(h);
    }
};

bool hookedForTests() {
#ifdef MR_TEST_HOOKS
    return GetEnvironmentVariableW(L"MAXVIDEOREPAIR_TEST_UPDATE_API", nullptr, 0) > 0;
#else
    return false;
#endif
}

std::string apiUrl() {
#ifdef MR_TEST_HOOKS
    wchar_t buf[512];
    if (GetEnvironmentVariableW(L"MAXVIDEOREPAIR_TEST_UPDATE_API", buf, 512) > 0) return toUtf8(buf);
#endif
    return "https://api.github.com/repos/" MR_REPO "/releases/latest";
}

// Downloads go only to the project's own release files.
bool isTrustedDownload(const std::string& url) {
#ifdef MR_TEST_HOOKS
    // The test server stands in for GitHub: "<server>/files/" stands in for the project's release files.
    if (hookedForTests()) {
        std::string prefix = apiUrl();
        const size_t scheme = prefix.find("://");
        const size_t path = scheme == std::string::npos ? std::string::npos : prefix.find('/', scheme + 3);
        if (path != std::string::npos) prefix.resize(path);
        prefix += "/files/";
        return url.rfind(prefix, 0) == 0;
    }
#endif
    static const std::string prefix = "https://github.com/" MR_REPO "/releases/download/";
    return url.rfind(prefix, 0) == 0;
}

// Sends a GET request and hands every piece of the answer to sink. Returns the HTTP status through status.
UpdateResult httpGet(const std::string& url, int& status, u64& totalSize, const std::function<bool(const u8*, size_t)>& sink, const std::atomic<bool>* cancel) {
    std::wstring wide = fromUtf8(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts)) return fail(UpdateError::BadResponse, "bad address");
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && !hookedForTests()) return fail(UpdateError::BadResponse, "not https");

    const std::wstring agent = fromUtf8("MaxVideoRepair/" MR_VERSION_STRING);
    WinHttpHandle session, connection, request;
    session.h = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) return fail(UpdateError::Network, std::to_string(GetLastError()));
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000);
    connection.h = WinHttpConnect(session.h, host, parts.nPort, 0);
    if (!connection.h) return fail(UpdateError::Network, std::to_string(GetLastError()));
    LPCWSTR accept[] = {L"*/*", nullptr};
    request.h = WinHttpOpenRequest(connection.h, L"GET", path, nullptr, WINHTTP_NO_REFERER, accept, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h) return fail(UpdateError::Network, std::to_string(GetLastError()));
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        return fail(UpdateError::Network, std::to_string(GetLastError()));
    }
    DWORD code = 0;
    DWORD size = sizeof code;
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
    status = int(code);

    wchar_t lengthText[32] = {};
    size = sizeof lengthText;
    totalSize = 0;
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lengthText, &size, WINHTTP_NO_HEADER_INDEX)) {
        totalSize = _wcstoui64(lengthText, nullptr, 10);
    }
    if (code != 200) return {};

    Bytes buf(256 * 1024);
    while (true) {
        if (cancel && cancel->load()) return fail(UpdateError::Cancelled);
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buf.data(), DWORD(buf.size()), &got)) return fail(UpdateError::Network, std::to_string(GetLastError()));
        if (got == 0) break;
        if (!sink(buf.data(), got)) return fail(UpdateError::Network, "write");
    }
    return {};
}

UpdateResult httpGetText(const std::string& url, std::string& text, int& status, const std::atomic<bool>* cancel) {
    u64 total = 0;
    return httpGet(url, status, total, [&](const u8* d, size_t n) {
        if (text.size() + n > kMaxResponse) return false;
        text.append(reinterpret_cast<const char*>(d), n);
        return true;
    }, cancel);
}

// ---------- SHA-256 ----------

bool sha256File(const fs::path& file, std::string& hex) {
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0));
    Bytes buf(1024 * 1024);
    while (ok) {
        DWORD got = 0;
        if (!ReadFile(f, buf.data(), DWORD(buf.size()), &got, nullptr)) ok = false;
        if (!ok || got == 0) break;
        ok = BCRYPT_SUCCESS(BCryptHashData(hash, buf.data(), got, 0));
    }
    u8 digest[32] = {};
    if (ok) ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof digest, 0));
    if (hash) BCryptDestroyHash(hash);
    CloseHandle(f);
    if (!ok) return false;
    static const char kHex[] = "0123456789abcdef";
    hex.clear();
    for (u8 b : digest) {
        hex += kHex[b >> 4];
        hex += kHex[b & 15];
    }
    return true;
}

// Finds the line "<hash>  <name>" in SHA256SUMS.txt.
std::string expectedHash(const std::string& sums, const std::string& name) {
    size_t pos = 0;
    while (pos < sums.size()) {
        size_t end = sums.find('\n', pos);
        if (end == std::string::npos) end = sums.size();
        std::string line = sums.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const size_t space = line.find(' ');
        if (space != 64) continue;
        size_t start = line.find_first_not_of(" *", space);
        if (start == std::string::npos || line.compare(start, std::string::npos, name) != 0) continue;
        std::string hash = line.substr(0, 64);
        for (char& c : hash) c = char(tolower(u8(c)));
        return hash;
    }
    return {};
}

// ---------- Installing ----------

std::vector<std::pair<fs::path, fs::path>> gMoved;  // <installed file, its previous version>
std::vector<fs::path> gAdded;                       // installed files that did not exist before

void rollback() {
    std::error_code ec;
    for (const auto& f : gAdded) fs::remove(f, ec);
    for (auto it = gMoved.rbegin(); it != gMoved.rend(); ++it) {
        fs::remove(it->first, ec);
        MoveFileExW(it->second.c_str(), it->first.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    gMoved.clear();
    gAdded.clear();
}

bool fileVersion(const fs::path& file, std::string& version) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(file.c_str(), &ignored);
    if (!size) return false;
    Bytes data(size);
    if (!GetFileVersionInfoW(file.c_str(), 0, size, data.data())) return false;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info) return false;
    version = std::to_string(HIWORD(info->dwProductVersionMS)) + "." + std::to_string(LOWORD(info->dwProductVersionMS)) + "." + std::to_string(HIWORD(info->dwProductVersionLS));
    return true;
}

} // namespace

std::string updateErrorText(const UpdateResult& r) {
    switch (r.error) {
        case UpdateError::None: return {};
        case UpdateError::Network: return trf(S::UpdErrNetwork, r.detail.c_str());
        case UpdateError::NoReleases: return tr(S::UpdErrNoReleases);
        case UpdateError::BadResponse: return tr(S::UpdErrBadResponse);
        case UpdateError::NoAsset: return tr(S::UpdErrNoAsset);
        case UpdateError::Checksum: return tr(S::UpdErrChecksum);
        case UpdateError::Signature: return tr(S::UpdErrSignature);
        case UpdateError::Folder: return trf(S::UpdErrFolder, r.detail.c_str());
        case UpdateError::Unpack: return tr(S::UpdErrUnpack);
        case UpdateError::Version: return tr(S::UpdErrVersion);
        case UpdateError::Cancelled: return tr(S::Cancelled);
    }
    return {};
}

int compareVersions(const std::string& a, const std::string& b) {
    const char* x = a.c_str();
    const char* y = b.c_str();
    if (*x == 'v' || *x == 'V') ++x;
    if (*y == 'v' || *y == 'V') ++y;
    for (int part = 0; part < 4; ++part) {
        char* xe = nullptr;
        char* ye = nullptr;
        const unsigned long xv = strtoul(x, &xe, 10);
        const unsigned long yv = strtoul(y, &ye, 10);
        if (xv != yv) return xv < yv ? -1 : 1;
        x = *xe == '.' ? xe + 1 : xe;
        y = *ye == '.' ? ye + 1 : ye;
    }
    return 0;
}

UpdateResult fetchLatestRelease(ReleaseInfo& out, const std::atomic<bool>* cancel) {
    std::string text;
    int status = 0;
    UpdateResult r = httpGetText(apiUrl(), text, status, cancel);
    if (!r.ok()) return r;
    if (status == 404) return fail(UpdateError::NoReleases);
    if (status != 200) return fail(UpdateError::Network, "HTTP " + std::to_string(status));

    Json root;
    if (!JsonParser(text).parse(root) || root.kind != Json::Object) return fail(UpdateError::BadResponse);
    std::string tag = root.str("tag_name");
    if (tag.empty()) return fail(UpdateError::BadResponse);
    if (tag[0] == 'v' || tag[0] == 'V') tag.erase(0, 1);
    out = ReleaseInfo{};
    out.version = tag;
    out.pageUrl = root.str("html_url");
    // This address opens in the browser, so it has to be the project's own page.
    if (!hookedForTests() && out.pageUrl.rfind(MR_REPO_URL "/", 0) != 0) out.pageUrl.clear();
    out.notes = root.str("body");

    const Json* assets = root.get("assets");
    if (!assets || assets->kind != Json::Array) return fail(UpdateError::NoAsset);
    const std::string wanted = "MaxVideoRepair-" + tag + "-win64.zip";
    for (const Json& a : assets->items) {
        const std::string name = a.str("name");
        const std::string url = a.str("browser_download_url");
        if (!isTrustedDownload(url)) continue;
        if (name == wanted) {
            out.archiveName = name;
            out.archiveUrl = url;
            if (const Json* size = a.get("size")) out.archiveSize = u64(size->number);
        } else if (name == "SHA256SUMS.txt") {
            out.sumsUrl = url;
        }
    }
    if (out.archiveUrl.empty() || out.sumsUrl.empty()) return fail(UpdateError::NoAsset);
    return {};
}

UpdateResult downloadRelease(const ReleaseInfo& release, fs::path& archive, const std::function<void(double)>& progress, const std::atomic<bool>* cancel) {
    std::string sums;
    int status = 0;
    UpdateResult r = httpGetText(release.sumsUrl, sums, status, cancel);
    if (!r.ok()) return r;
    if (status != 200) return fail(UpdateError::Network, "HTTP " + std::to_string(status));
    const std::string expected = expectedHash(sums, release.archiveName);
    if (expected.empty()) return fail(UpdateError::Checksum);

    archive = tempDirectory() / L"update.zip";
    HANDLE f = CreateFileW(archive.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return fail(UpdateError::Network, "temp file");
    u64 written = 0;
    u64 total = release.archiveSize;
    r = httpGet(release.archiveUrl, status, total, [&](const u8* d, size_t n) {
        if (written + n > kMaxArchive) return false;
        DWORD done = 0;
        if (!WriteFile(f, d, DWORD(n), &done, nullptr) || done != n) return false;
        written += n;
        if (progress && total) progress(double(written) / double(total));
        return true;
    }, cancel);
    CloseHandle(f);
    if (r.ok() && status != 200) r = fail(UpdateError::Network, "HTTP " + std::to_string(status));
    std::string actual;
    if (r.ok() && (!sha256File(archive, actual) || actual != expected)) r = fail(UpdateError::Checksum);
    if (!r.ok()) {
        std::error_code ec;
        fs::remove(archive, ec);
    }
    return r;
}

SignatureState checkSignature(const fs::path& file, std::string* signer) {
    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof fileInfo;
    fileInfo.pcwszFilePath = file.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof data;
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &fileInfo;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    if (status == TRUST_E_NOSIGNATURE || status == TRUST_E_SUBJECT_FORM_UNKNOWN || status == TRUST_E_PROVIDER_UNKNOWN) return SignatureState::Unsigned;
    if (status != ERROR_SUCCESS) return SignatureState::Invalid;
    if (!signer) return SignatureState::Valid;

    HCERTSTORE store = nullptr;
    HCRYPTMSG message = nullptr;
    if (CryptQueryObject(CERT_QUERY_OBJECT_FILE, file.c_str(), CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED, CERT_QUERY_FORMAT_FLAG_BINARY, 0,
                         nullptr, nullptr, nullptr, &store, &message, nullptr)) {
        DWORD size = 0;
        if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, nullptr, &size) && size) {
            Bytes info(size);
            if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, info.data(), &size)) {
                PCCERT_CONTEXT cert = CertFindCertificateInStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_SUBJECT_CERT,
                                                                 reinterpret_cast<const CERT_INFO*>(info.data()), nullptr);
                if (cert) {
                    wchar_t name[256] = {};
                    CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
                    *signer = toUtf8(name);
                    CertFreeCertificateContext(cert);
                }
            }
        }
    }
    if (message) CryptMsgClose(message);
    if (store) CertCloseStore(store, 0);
    return SignatureState::Valid;
}

UpdateResult installRelease(const fs::path& archive, const std::string& version) {
    gMoved.clear();
    gAdded.clear();
    std::error_code ec;
    const fs::path dir = exeDirectory();
    const fs::path staging = dir / (kStagingPrefix + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(staging, ec);
    fs::create_directories(staging / L"new", ec);
    if (ec) return fail(UpdateError::Folder, ec.message());
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code e;
            fs::remove_all(path, e);
        }
    } cleanup{staging};

    // The tar built into Windows reads ZIP. It runs inside the staging folder with plain relative names,
    // because it is unreliable with non-Latin letters in a path.
    const fs::path local = staging / L"update.zip";
    fs::copy_file(archive, local, fs::copy_options::overwrite_existing, ec);
    if (ec) return fail(UpdateError::Folder, ec.message());
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring command = L"\"" + std::wstring(system) + L"\\tar.exe\" -xf update.zip -C new";
    ProcessResult unpack = runProcess(command, nullptr, 64 * 1024, staging.c_str());
    if (!unpack.started || unpack.exitCode != 0) return fail(UpdateError::Unpack, unpack.output);

    const fs::path newDir = staging / L"new";
    const fs::path newExe = newDir / L"MaxVideoRepair.exe";
    std::string inside;
    if (!fileVersion(newExe, inside)) return fail(UpdateError::Unpack, "MaxVideoRepair.exe not found");
    if (compareVersions(inside, version) != 0) return fail(UpdateError::Version, inside);

    // A signed program accepts only the same signer. Without a signature there is nothing to compare, and
    // a broken signature is refused always.
    wchar_t self[MAX_PATH * 4];
    DWORD selfLen = GetModuleFileNameW(nullptr, self, DWORD(sizeof(self) / sizeof(self[0])));
    std::string selfSigner, newSigner;
    const SignatureState selfState = checkSignature(fs::path(std::wstring(self, selfLen)), &selfSigner);
    const SignatureState newState = checkSignature(newExe, &newSigner);
    if (newState == SignatureState::Invalid) return fail(UpdateError::Signature);
    if (selfState == SignatureState::Valid && (newState != SignatureState::Valid || newSigner != selfSigner)) return fail(UpdateError::Signature);

    for (fs::directory_iterator it(newDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        const fs::path target = dir / it->path().filename();
        if (fs::exists(target, e2)) {
            fs::path old = target;
            old += kOldSuffix;
            // A leftover of an earlier update may still be held by a running program: then it gets another name.
            if (!DeleteFileW(old.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
                old += std::to_wstring(GetTickCount());
                old += kOldSuffix;
            }
            if (!MoveFileExW(target.c_str(), old.c_str(), 0)) {
                const std::string why = std::to_string(GetLastError());
                rollback();
                return fail(UpdateError::Folder, why);
            }
            gMoved.emplace_back(target, old);
        } else {
            gAdded.push_back(target);
        }
        if (!MoveFileExW(it->path().c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const std::string why = std::to_string(GetLastError());
            rollback();
            return fail(UpdateError::Folder, why);
        }
    }
    if (ec) {
        const std::string why = ec.message();
        rollback();
        return fail(UpdateError::Folder, why);
    }
    return {};
}

bool launchInstalledOrRollback() {
    const fs::path exe = exeDirectory() / L"MaxVideoRepair.exe";
    std::wstring command = L"\"" + exe.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        rollback();
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    gMoved.clear();
    gAdded.clear();
    return true;
}

void removeUpdateLeftovers() {
    std::error_code ec;
    for (fs::directory_iterator it(exeDirectory(), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().wstring();
        std::error_code e2;
        const std::wstring suffix = kOldSuffix;
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            fs::remove(it->path(), e2);
        } else if (name.rfind(kStagingPrefix, 0) == 0) {
            const DWORD pid = DWORD(wcstoul(name.c_str() + wcslen(kStagingPrefix), nullptr, 10));
            if (pid != GetCurrentProcessId()) fs::remove_all(it->path(), e2);
        }
    }
}

} // namespace mr
