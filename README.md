# Qvantum-Music-tg-bot
It finds music by audio , video , instagram , tik tok or even youtube links . You can find your favorite authors music nonlimit
 Its basic code :
 
 
 #include <tgbot/tgbot.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <regex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using json = nlohmann::json;

struct Track {
    std::string id;
    std::string title;
    std::string artist;
    std::string duration;
};

class BotMemory {
private:
    std::mutex mtx;
    std::unordered_map<int64_t, std::vector<Track>> searchCache;
    std::unordered_map<std::string, std::string> fileIdCache;

public:
    void saveSearch(int64_t chatId, const std::vector<Track>& tracks) {
        std::lock_guard<std::mutex> lock(mtx);
        searchCache[chatId] = tracks;
    }

    std::vector<Track> getSearch(int64_t chatId) {
        std::lock_guard<std::mutex> lock(mtx);
        auto it = searchCache.find(chatId);
        return (it != searchCache.end()) ? it->second : std::vector<Track>{};
    }

    bool getFileId(const std::string& trackId, std::string& outId) {
        std::lock_guard<std::mutex> lock(mtx);
        auto it = fileIdCache.find(trackId);
        if (it != fileIdCache.end()) {
            outId = it->second;
            return true;
        }
        return false;
    }

    void saveFileId(const std::string& trackId, const std::string& fileId) {
        std::lock_guard<std::mutex> lock(mtx);
        fileIdCache[trackId] = fileId;
    }
};

std::string sanitizeArg(const std::string& input) {
    std::string clean;
    clean.reserve(input.size());
    for (char c : input) {
        if (c != '"' && c != '`' && c != '$' && c != ';' && c != '|' && c != '&' && c != '\n' && c != '\r') {
            clean.push_back(c);
        }
    }
    return clean;
}

std::string runCommand(const std::string& cmd) {
    std::array<char, 4096> buffer;
    std::string result;
#ifdef _WIN32
    std::unique_ptr<FILE, decltype(&_pclose)> pipe(_popen(cmd.c_str(), "r"), _pclose);
#else
    std::unique_ptr<FILE, decltype(&pclose)> pipe(popen(cmd.c_str(), "r"), pclose);
#endif
    if (!pipe) return "";
    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe.get()) != nullptr) {
        result += buffer.data();
    }
    return result;
}

std::string formatDuration(int seconds) {
    int mins = seconds / 60;
    int secs = seconds % 60;
    return std::to_string(mins) + ":" + (secs < 10 ? "0" : "") + std::to_string(secs);
}

TgBot::InlineKeyboardMarkup::Ptr buildTrackKeyboard(const std::vector<Track>& tracks, size_t offset) {
    auto keyboard = std::make_shared<TgBot::InlineKeyboardMarkup>();
    size_t limit = std::min(offset + 8, tracks.size());

    for (size_t i = offset; i < limit; ++i) {
        auto btn = std::make_shared<TgBot::InlineKeyboardButton>();
        btn->text = "• " + tracks[i].duration + " • " + tracks[i].title + " — " + tracks[i].artist;
        btn->callbackData = "dl:" + tracks[i].id;
        keyboard->inlineKeyboard.push_back({btn});
    }

    if (limit < tracks.size()) {
        auto moreBtn = std::make_shared<TgBot::InlineKeyboardButton>();
        moreBtn->text = "➕ More tracks";
        moreBtn->callbackData = "more:" + std::to_string(limit);
        keyboard->inlineKeyboard.push_back({moreBtn});
    }

    return keyboard;
}

int main() {
    const char* tokenEnv = std::getenv("BOT_TOKEN");
    const char* adminEnv = std::getenv("ADMIN_ID");

    if (!tokenEnv) {
        std::cerr << "Error: BOT_TOKEN environment variable is not set." << std::endl;
        return 1;
    }

    const std::string BOT_TOKEN = tokenEnv;
    const int64_t ADMIN_ID = adminEnv ? std::stoll(adminEnv) : 0;

    TgBot::Bot bot(BOT_TOKEN);
    BotMemory memory;

    sqlite3* db = nullptr;
    if (sqlite3_open("qvantum.db", &db) != SQLITE_OK) {
        std::cerr << "Failed to open SQLite database." << std::endl;
        return 1;
    }
    sqlite3_exec(db, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS chats (chat_id INTEGER PRIMARY KEY, type INTEGER);", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS cached_tracks (track_id TEXT PRIMARY KEY, file_id TEXT);", nullptr, nullptr, nullptr);

    {
        sqlite3_stmt* stmt;
        if (sqlite3_prepare_v2(db, "SELECT track_id, file_id FROM cached_tracks;", -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char* tid = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
                const char* fid = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                if (tid && fid) memory.saveFileId(tid, fid);
            }
            sqlite3_finalize(stmt);
        }
    }

    std::mutex dbMutex;
    std::regex linkRegex(R"((tiktok\.com|instagram\.com|youtube\.com|youtu\.be))", std::regex::icase);

    bot.getEvents().onCommand("start", [&](TgBot::Message::Ptr message) {
        {
            std::lock_guard<std::mutex> lock(dbMutex);
            sqlite3_stmt* stmt;
            if (sqlite3_prepare_v2(db, "INSERT OR IGNORE INTO chats (chat_id, type) VALUES (?, ?);", -1, &stmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(stmt, 1, message->chat->id);
                sqlite3_bind_int(stmt, 2, static_cast<int>(message->chat->type));
                sqlite3_step(stmt);
                sqlite3_finalize(stmt);
            }
        }

        std::string welcome =
            "🇺🇿 Qo'shiq nomini yozing yoki TikTok, Instagram va YouTube havolasini yuboring — darrov yaxshi sifatda topib beraman.\n\n"
            "🇷🇺 Напиши название песни или кинь ссылку из TikTok, Instagram и YouTube — найду и пришлю в лучшем качестве.\n\n"
            "🇬🇧 Send a song name or paste a link from TikTok, Instagram, or YouTube — I'll find and send it in high quality ✨";
        bot.getApi().sendMessage(message->chat->id, welcome);
    });

    bot.getEvents().onCommand("stats", [&](TgBot::Message::Ptr message) {
        if (!message->from || message->from->id != ADMIN_ID) return;

        int members = 0, groups = 0;
        {
            std::lock_guard<std::mutex> lock(dbMutex);
            sqlite3_stmt* stmt;
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM chats WHERE type = 0;", -1, &stmt, nullptr) == SQLITE_OK) {
                if (sqlite3_step(stmt) == SQLITE_ROW) members = sqlite3_column_int(stmt, 0);
                sqlite3_finalize(stmt);
            }
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM chats WHERE type != 0;", -1, &stmt, nullptr) == SQLITE_OK) {
                if (sqlite3_step(stmt) == SQLITE_ROW) groups = sqlite3_column_int(stmt, 0);
                sqlite3_finalize(stmt);
            }
        }

        bot.getApi().sendMessage(
            message->chat->id,
            "👥 Active members: " + std::to_string(members) +
            "\n👥 Groups and channels: " + std::to_string(groups)
        );
    });

    bot.getEvents().onNonCommandMessage([&](TgBot::Message::Ptr message) {
        if (message->text.empty()) return;

        std::thread([&, message]() {
            std::string rawQuery = message->text;
            std::string safeQuery = sanitizeArg(rawQuery);
            int64_t chatId = message->chat->id;

            if (std::regex_search(safeQuery, linkRegex)) {
                bot.getApi().sendChatAction(chatId, "upload_video");
                std::string outFile = "vid_" + std::to_string(chatId) + "_" + std::to_string(message->messageId) + ".mp4";
                std::string cmd = "yt-dlp -f \"best[ext=mp4]/best\" --no-playlist -o \"" + outFile + "\" \"" + safeQuery + "\"";
                runCommand(cmd);

                try {
                    bot.getApi().sendVideo(chatId, TgBot::InputFile::fromFile(outFile, "video/mp4"));
                } catch (...) {
                    bot.getApi().sendMessage(chatId, "❌ Failed to download video.");
                }
                std::remove(outFile.c_str());
            } else {
                bot.getApi().sendChatAction(chatId, "typing");
                std::string cmd = "yt-dlp --flat-playlist -J \"ytsearch24:" + safeQuery + "\"";
                std::string rawJson = runCommand(cmd);

                try {
                    auto parsed = json::parse(rawJson);
                    std::vector<Track> results;
                    if (parsed.contains("entries") && parsed["entries"].is_array()) {
                        for (const auto& entry : parsed["entries"]) {
                            Track t;
                            t.id = entry.value("id", "");
                            t.title = entry.value("title", "Unknown");
                            t.artist = entry.value("uploader", "Artist");
                            int dur = entry.contains("duration") && entry["duration"].is_number()
                                          ? entry["duration"].get<int>()
                                          : 0;
                            t.duration = formatDuration(dur);
                            if (!t.id.empty()) results.push_back(t);
                        }
                    }

                    if (!results.empty()) {
                        memory.saveSearch(chatId, results);
                        auto kb = buildTrackKeyboard(results, 0);
                        bot.getApi().sendMessage(chatId, "🎧 " + rawQuery, nullptr, nullptr, kb);
                    } else {
                        bot.getApi().sendMessage(chatId, "Nothing found.");
                    }
                } catch (...) {
                    bot.getApi().sendMessage(chatId, "Nothing found.");
                }
            }
        }).detach();
    });

    bot.getEvents().onCallbackQuery([&](TgBot::CallbackQuery::Ptr query) {
        std::thread([&, query]() {
            if (!query->message) return;
