#include <windows.h>
#include <winhttp.h>
#include <iostream>
#include <iomanip>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <unordered_map>
#include <regex>
#include <cstdio>
#include <memory>
#include <array>

#pragma comment(lib, "winhttp.lib")

// ============================================================================
// 1. ASOSIY SOZLAMALAR (O'ZINGIZNIKINI YOZING)
// ============================================================================
const std::string BOT_TOKEN = "BU_YERGA_BOT_TOKEN_QOYING";
const long long ADMIN_ID = 123456789; // @userinfobot dan olingan ID raqamingiz

// ============================================================================
// 2. TEZKOR RAM KESH VA MA'LUMOTLAR BAZASI
// ============================================================================
struct Track {
    std::string id;
    std::string title;
    std::string duration;
};

class BotStorage {
private:
    std::mutex mtx;
    std::unordered_map<std::string, std::string> cachedFileIds;
    std::unordered_map<long long, int> users;

public:
    BotStorage() {
        loadUsersFromDisk();
    }

    void addUser(long long chatId, bool isGroup) {
        std::lock_guard<std::mutex> lock(mtx);
        if (users.find(chatId) == users.end()) {
            users[chatId] = isGroup ? 1 : 0;
            std::ofstream file("users_db.txt", std::ios::app);
            if (file.is_open()) {
                file << chatId << " " << (isGroup ? 1 : 0) << "\n";
            }
        }
    }

    void loadUsersFromDisk() {
        std::ifstream file("users_db.txt");
        long long id;
        int type;
        while (file >> id >> type) {
            users[id] = type;
        }
    }

    std::pair<int, int> getStats() {
        std::lock_guard<std::mutex> lock(mtx);
        int members = 0, groups = 0;
        for (const auto& pair : users) {
            if (pair.second == 0) members++;
            else groups++;
        }
        return {members, groups};
    }

    bool getCachedFileId(const std::string& trackId, std::string& outFileId) {
        std::lock_guard<std::mutex> lock(mtx);
        auto it = cachedFileIds.find(trackId);
        if (it != cachedFileIds.end()) {
            outFileId = it->second;
            return true;
        }
        return false;
    }

    void saveCachedFileId(const std::string& trackId, const std::string& fileId) {
        std::lock_guard<std::mutex> lock(mtx);
        cachedFileIds[trackId] = fileId;
    }
};

BotStorage storage;

// ============================================================================
// 3. YORDAMCHI FUNKSIYALAR
// ============================================================================
std::string urlEncode(const std::string& value) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex;
    for (unsigned char c : value) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << c;
        } else {
            escaped << std::uppercase << '%' << std::setw(2) << int(c) << std::nouppercase;
        }
    }
    return escaped.str();
}

std::string sanitizeShell(const std::string& input) {
    std::string clean;
    for (char c : input) {
        if (c != '"' && c != '`' && c != '$' && c != ';' && c != '|' && c != '&' && c != '\n' && c != '\r') {
            clean.push_back(c);
        }
    }
    return clean;
}

std::string runCommand(const std::string& cmd) {
    std::array<char, 4096> buffer{};
    std::string result;
    std::unique_ptr<FILE, decltype(&_pclose)> pipe(_popen(cmd.c_str(), "r"), _pclose);
    if (!pipe) return "";
    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        result += buffer.data();
    }
    return result;
}

std::string extractJsonString(const std::string& json, const std::string& key, size_t startPos = 0) {
    std::string searchKey = "\"" + key + "\":\"";
    size_t pos = json.find(searchKey, startPos);
    if (pos == std::string::npos) return "";
    pos += searchKey.length();
    std::string result;
    for (size_t i = pos; i < json.length(); ++i) {
        if (json[i] == '"' && json[i - 1] != '\\') break;
        result += json[i];
    }
    return result;
}

// ============================================================================
// 4. TELEGRAM API BILAN ISHLASH (WINHTTP + CURL UPLOAD)
// ============================================================================
std::string tgApiGet(const std::string& method, const std::string& params = "") {
    std::wstring wHost = L"api.telegram.org";
    std::string path = "/bot" + BOT_TOKEN + "/" + method + (params.empty() ? "" : "?" + params);
    std::wstring wPath(path.begin(), path.end());

    HINTERNET hSession = WinHttpOpen(L"QvantumEngine/2.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return "";

    HINTERNET hConnect = WinHttpConnect(hSession, wHost.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return "";
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", wPath.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    std::string response;

    if (hRequest && WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(hRequest, NULL)) {
        DWORD dwSize = 0;
        do {
            WinHttpQueryDataAvailable(hRequest, &dwSize);
            if (dwSize > 0) {
                std::string buffer(dwSize, 0);
                DWORD dwDownloaded = 0;
                WinHttpReadData(hRequest, &buffer[0], dwSize, &dwDownloaded);
                response.append(buffer, 0, dwDownloaded);
            }
        } while (dwSize > 0);
    }

    if (hRequest) WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return response;
}

std::string tgUploadMedia(long long chatId, const std::string& filePath, const std::string& mediaType) {
    std::string method = (mediaType == "audio") ? "sendAudio" : "sendVideo";
    std::string mime = (mediaType == "audio") ? "audio/mpeg" : "video/mp4";
    std::string cmd = "curl -s -F chat_id=" + std::to_string(chatId) +
                      " -F " + mediaType + "=@\"" + filePath + ";type=" + mime + "\"" +
                      " https://telegram.org" + BOT_TOKEN + "/" + method;
    return runCommand(cmd);
}

void sendMessage(long long chatId, const std::string& text, const std::string& replyMarkup = "") {
    std::string params = "chat_id=" + std::to_string(chatId) + "&text=" + urlEncode(text);
    if (!replyMarkup.empty()) {
        params += "&reply_markup=" + urlEncode(replyMarkup);
    }
    tgApiGet("sendMessage", params);
}

// ============================================================================
// 5. MUSIQA QIDIRISH VA YUKLASH MANTIQI
// ============================================================================
void handleSearch(long long chatId, const std::string& query) {
    tgApiGet("sendChatAction", "chat_id=" + std::to_string(chatId) + "&action=typing");

    std::string safeQuery = sanitizeShell(query);
    std::string cmd = "yt-dlp --flat-playlist --print \"%(id)s|%(duration_string)s|%(title)s\" \"ytsearch8:" + safeQuery + "\"";
    std::string output = runCommand(cmd);

    std::istringstream stream(output);
    std::string line;
    std::vector<Track> tracks;

    while (std::getline(stream, line)) {
        size_t p1 = line.find('|');
        size_t p2 = line.find('|', p1 + 1);
        if (p1 != std::string::npos && p2 != std::string::npos) {
            Track t;
            t.id = line.substr(0, p1);
            t.duration = line.substr(p1 + 1, p2 - p1 - 1);
            t.title = line.substr(p2 + 1);
            if (t.title.length() > 42) t.title = t.title.substr(0, 39) + "...";
            tracks.push_back(t);
        }
    }

    if (tracks.empty()) {
        sendMessage(chatId, "❌ Hech narsa topilmadi / Ничего не найдено.");
        return;
    }

    std::string keyboard = "{\"inline_keyboard\":[";
    for (size_t i = 0; i < tracks.size(); ++i) {
        std::string btnText = "• " + tracks[i].duration + " • " + tracks[i].title;
        std::string cleanBtn;
        for (char c : btnText) {
            if (c != '"' && c != '\\') cleanBtn += c;
        }

        keyboard += "[{\"text\":\"" + cleanBtn + "\",\"callback_data\":\"dl:" + tracks[i].id + "\"}]";
        if (i + 1 < tracks.size()) keyboard += ",";
    }
    keyboard += "]}";

    sendMessage(chatId, "🎧 " + query, keyboard);
}

void handleDownloadAudio(long long chatId, const std::string& trackId, const std::string& callbackId) {
    tgApiGet("answerCallbackQuery", "callback_query_id=" + callbackId + "&text=" + urlEncode("⚡ Yuklanmoqda..."));

    std::string cachedId;
    if (storage.getCachedFileId(trackId, cachedId)) {
        tgApiGet("sendAudio", "chat_id=" + std::to_string(chatId) + "&audio=" + cachedId);
        return;
    }

    tgApiGet("sendChatAction", "chat_id=" + std::to_string(chatId) + "&action=upload_audio");
    std::string safeId = sanitizeShell(trackId);
    std::string mp3File = safeId + ".mp3";

    std::string cmd = "yt-dlp -x --audio-format mp3 --audio-quality 0 -o \"" + safeId + ".%(ext)s\" \"https://youtu.be" + safeId + "\"";
    runCommand(cmd);

    std::string uploadResp = tgUploadMedia(chatId, mp3File, "audio");
    std::string fileId = extractJsonString(uploadResp, "file_id");
    if (!fileId.empty()) {
        storage.saveCachedFileId(trackId, fileId);
    }

    std::remove(mp3File.c_str());
}

void handleDownloadVideo(long long chatId, const std::string& url) {
    tgApiGet("sendChatAction", "chat_id=" + std::to_string(chatId) + "&action=upload_video");
    std::string safeUrl = sanitizeShell(url);
std::string mp4File = "vid_" + std::to_string(chatId) + "_" + std::to_string(GetTickCount64()) + ".mp4";
std::string cmd = "yt-dlp -f "best[ext=mp4]/best" --no-playlist -o "" + mp4File + "" "" + safeUrl + """;
runCommand(cmd);
tgUploadMedia(chatId, mp4File, "video");
std::remove(mp4File.c_str());
}
// ============================================================================
// 6. ASOSIY DASTUR (LONG POLLING LOOP)
// ============================================================================
int main() {
SetConsoleOutputCP(CP_UTF8);
std::cout << "🚀 Qvantum Music C++ Engine ishga tushirilmoqda..." << std::endl;
std::string me = tgApiGet("getMe");
if (me.find(""ok":true") == std::string::npos) {
std::cerr << "❌ XATO: BOT_TOKEN noto'g'ri yoki internet yo'q!" << std::endl;
return 1;
}
std::string botUsername = extractJsonString(me, "username");
std::cout << "✅ MUVAFFAQIYAT! Bot ulandi: @" << botUsername << std::endl;
std::regex linkRegex(R"((tiktok.com|instagram.com|youtube.com|youtu.be))", std::regex::icase);
long long offset = 0;
while (true) {
std::string updates = tgApiGet("getUpdates", "timeout=20&offset=" + std::to_string(offset));
size_t pos = 0;
while ((pos = updates.find(""update_id":", pos)) != std::string::npos) {
long long updateId = std::stoll(updates.substr(pos + 12));
offset = updateId + 1;
size_t nextUpdate = updates.find(""update_id":", pos + 12);
std::string block = updates.substr(pos, nextUpdate - pos);
if (block.find(""callback_query":") != std::string::npos) {
std::string cbId = extractJsonString(block, "id");
std::string data = extractJsonString(block, "data");
size_t chatPos = block.find(""chat":{"id":");
if (chatPos != std::string::npos && data.rfind("dl:", 0) == 0) {
long long chatId = std::stoll(block.substr(chatPos + 13));
std::string trackId = data.substr(3);
std::thread(handleDownloadAudio, chatId, trackId, cbId).detach();
}
} else if (block.find(""message":") != std::string::npos) {
size_t chatPos = block.find(""chat":{"id":");
if (chatPos != std::string::npos) {
long long chatId = std::stoll(block.substr(chatPos + 13));
std::string chatType = extractJsonString(block, "type", chatPos);
storage.addUser(chatId, chatType != "private");
std::string text = extractJsonString(block, "text");
if (!text.empty()) {
if (text.rfind("/start", 0) == 0) {
std::string welcome =
"🇺🇿 Qo'shiq nomini yozing yoki TikTok, Instagram va YouTube havolasini yuboring — darrov yaxshi sifatda topib beraman.\n\n"
"🇷🇺 Напиши название песни или кинь ссылку из TikTok, Instagram и YouTube — найду и пришлю в лучшем качестве.\n\n"
"🇬🇧 Send a song name or paste a link from TikTok, Instagram, or YouTube — I'll find and send it in high quality ✨";
std::thread(sendMessage, chatId, welcome, "").detach();
} else if (text == "/stats" && chatId == ADMIN_ID) {
auto stats = storage.getStats();
std::string msg = "👥 Active members: " + std::to_string(stats.first) +
"\n👥 Groups and channels: " + std::to_string(stats.second);
std::thread(sendMessage, chatId, msg, "").detach();
} else if (std::regex_search(text, linkRegex)) {
std::thread(handleDownloadVideo, chatId, text).detach();
} else {
std::thread(handleSearch, chatId, text).detach();
}
}
}
}
pos += 12;
}
}
return 0;
}