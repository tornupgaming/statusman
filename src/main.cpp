#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cmath>
#include <string>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// --- Data structs ---

struct TokenInfo {
    int input_tokens;
    int cache_create;
    int cache_read;
    int context_size;
    int total_used;
    int pct_used;
    int pct_remain;
};

struct UsageTier {
    double utilization;
    char reset_str[64];
    bool valid;
};

struct ExtraUsage {
    bool enabled;
    double utilization;
    double used_credits;
    double monthly_limit;
    char reset_str[64];
};

struct UsageData {
    UsageTier five_hour;
    UsageTier seven_day;
    ExtraUsage extra;
    bool loaded;
};

// --- ANSI colors (matching PS1 exactly) ---

static constexpr const char* BLUE    = "\x1b[38;2;0;153;255m";
static constexpr const char* ORANGE  = "\x1b[38;2;255;176;85m";
static constexpr const char* GREEN   = "\x1b[38;2;0;160;0m";
static constexpr const char* CYAN    = "\x1b[38;2;46;149;153m";
static constexpr const char* RED     = "\x1b[38;2;255;85;85m";
static constexpr const char* YELLOW  = "\x1b[38;2;230;200;0m";
static constexpr const char* WHITE   = "\x1b[38;2;220;220;220m";
static constexpr const char* DIM     = "\x1b[2m";
static constexpr const char* RESET   = "\x1b[0m";

// --- Helpers ---

static void format_tokens(int num, char* buf, size_t sz) {
    if (num >= 1000000) {
        snprintf(buf, sz, "%.1fm", num / 1000000.0);
    } else if (num >= 1000) {
        snprintf(buf, sz, "%dk", num / 1000);
    } else {
        snprintf(buf, sz, "%d", num);
    }
}

static void format_comma(int num, char* buf, size_t sz) {
    // format with comma separators
    char raw[32];
    snprintf(raw, sizeof(raw), "%d", num);
    int len = (int)strlen(raw);
    int commas = (len - 1) / 3;
    int total = len + commas;
    if (total >= (int)sz) { snprintf(buf, sz, "%d", num); return; }

    buf[total] = '\0';
    int src = len - 1;
    int dst = total - 1;
    int count = 0;
    while (src >= 0) {
        buf[dst--] = raw[src--];
        count++;
        if (count % 3 == 0 && src >= 0) {
            buf[dst--] = ',';
        }
    }
}

static const char* bar_color(int pct) {
    if (pct >= 90) return RED;
    if (pct >= 70) return YELLOW;
    if (pct >= 50) return ORANGE;
    return GREEN;
}

static void build_bar(std::string& out, int pct, int width) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int filled = (int)round(pct * width / 100.0);
    int empty = width - filled;

    out += bar_color(pct);
    for (int i = 0; i < filled; i++) out += "\xe2\x97\x8f"; // ●
    out += DIM;
    for (int i = 0; i < empty; i++) out += "\xe2\x97\x8b";  // ○
    out += RESET;
}

// pad visible text to column width (ANSI codes don't count)
static void pad_to(std::string& out, int visible_len, int col_width) {
    int pad = col_width - visible_len;
    if (pad > 0) out.append(pad, ' ');
}

// Parse ISO8601 "2026-02-25T14:30:00Z" to local time_t
static bool parse_iso8601(const char* iso, struct tm* local_out) {
    int y, mon, d, h, m, s;
    if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &y, &mon, &d, &h, &m, &s) < 6) return false;

    struct tm utc_tm = {};
    utc_tm.tm_year = y - 1900;
    utc_tm.tm_mon = mon - 1;
    utc_tm.tm_mday = d;
    utc_tm.tm_hour = h;
    utc_tm.tm_min = m;
    utc_tm.tm_sec = s;

    time_t utc_time = _mkgmtime(&utc_tm);
    if (utc_time == -1) return false;

    localtime_s(local_out, &utc_time);
    return true;
}

// Format as "h:mmam"
static void format_time_short(const struct tm* t, char* buf, size_t sz) {
    int hour12 = t->tm_hour % 12;
    if (hour12 == 0) hour12 = 12;
    const char* ampm = t->tm_hour >= 12 ? "pm" : "am";
    snprintf(buf, sz, "%d:%02d%s", hour12, t->tm_min, ampm);
}

// Format as "feb 25, 3:00pm"
static void format_datetime(const struct tm* t, char* buf, size_t sz) {
    static const char* months[] = {"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    int hour12 = t->tm_hour % 12;
    if (hour12 == 0) hour12 = 12;
    const char* ampm = t->tm_hour >= 12 ? "pm" : "am";
    snprintf(buf, sz, "%s %d, %d:%02d%s", months[t->tm_mon], t->tm_mday, hour12, t->tm_min, ampm);
}

// Format as "mar 1"
static void format_date_short(const struct tm* t, char* buf, size_t sz) {
    static const char* months[] = {"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    snprintf(buf, sz, "%s %d", months[t->tm_mon], t->tm_mday);
}

// --- Cache path ---

static std::string get_cache_path() {
    const char* temp = getenv("TEMP");
    if (!temp) temp = getenv("TMP");
    if (!temp) return "";
    return std::string(temp) + "\\statusman-usage-cache.json";
}

static std::string get_creds_path() {
    const char* home = getenv("USERPROFILE");
    if (!home) return "";
    return std::string(home) + "\\.claude\\.credentials.json";
}

// Check cache age in seconds, returns -1 if no cache
static double get_cache_age(const std::string& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    wchar_t wpath[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath, MAX_PATH);
    if (!GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) return -1.0;

    FILETIME now_ft;
    GetSystemTimeAsFileTime(&now_ft);

    ULARGE_INTEGER now_u, file_u;
    now_u.LowPart = now_ft.dwLowDateTime;
    now_u.HighPart = now_ft.dwHighDateTime;
    file_u.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    file_u.HighPart = fad.ftLastWriteTime.dwHighDateTime;

    return (double)(now_u.QuadPart - file_u.QuadPart) / 10000000.0; // 100ns units → seconds
}

// --- File I/O ---

static std::string read_file(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::string buf(sz, '\0');
    fread(buf.data(), 1, sz, f);
    fclose(f);
    return buf;
}

static bool write_file(const std::string& path, const std::string& data) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return true;
}

// --- WinHTTP fetch ---

static std::string fetch_usage(const std::string& access_token) {
    HINTERNET session = WinHttpOpen(L"statusman/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return "";

    HINTERNET connect = WinHttpConnect(session, L"api.anthropic.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect) { WinHttpCloseHandle(session); return ""; }

    HINTERNET request = WinHttpOpenRequest(connect, L"GET", L"/api/oauth/usage",
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) { WinHttpCloseHandle(connect); WinHttpCloseHandle(session); return ""; }

    // Timeouts: 5s resolve, 5s connect, 5s send, 5s receive
    WinHttpSetTimeouts(request, 5000, 5000, 5000, 5000);

    // Build headers
    std::wstring headers = L"Accept: application/json\r\n";
    headers += L"Content-Type: application/json\r\n";
    headers += L"anthropic-beta: oauth-2025-04-20\r\n";

    // Convert access token to wide string for Authorization header
    std::wstring auth_header = L"Authorization: Bearer ";
    int wlen = MultiByteToWideChar(CP_UTF8, 0, access_token.c_str(), -1, nullptr, 0);
    std::wstring wtoken(wlen - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, access_token.c_str(), -1, wtoken.data(), wlen);
    auth_header += wtoken;
    headers += auth_header + L"\r\n";

    WinHttpAddRequestHeaders(request, headers.c_str(), (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);

    std::string result;
    if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {

        DWORD status_code = 0;
        DWORD status_size = sizeof(status_code);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);

        if (status_code == 200) {
            DWORD bytes_available;
            while (WinHttpQueryDataAvailable(request, &bytes_available) && bytes_available > 0) {
                size_t offset = result.size();
                result.resize(offset + bytes_available);
                DWORD bytes_read = 0;
                WinHttpReadData(request, result.data() + offset, bytes_available, &bytes_read);
                result.resize(offset + bytes_read);
            }
        }
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
}

// --- Parse usage data ---

static UsageData parse_usage(const json& j) {
    UsageData ud = {};

    // five_hour
    if (j.contains("five_hour") && j["five_hour"].is_object()) {
        auto& fh = j["five_hour"];
        if (fh.contains("utilization") && !fh["utilization"].is_null()) {
            ud.five_hour.utilization = fh["utilization"].get<double>();
            ud.five_hour.valid = true;
            if (fh.contains("resets_at") && fh["resets_at"].is_string()) {
                struct tm local_t;
                if (parse_iso8601(fh["resets_at"].get<std::string>().c_str(), &local_t)) {
                    format_time_short(&local_t, ud.five_hour.reset_str, sizeof(ud.five_hour.reset_str));
                }
            }
        }
    }

    // seven_day
    if (j.contains("seven_day") && j["seven_day"].is_object()) {
        auto& sd = j["seven_day"];
        if (sd.contains("utilization") && !sd["utilization"].is_null()) {
            ud.seven_day.utilization = sd["utilization"].get<double>();
            ud.seven_day.valid = true;
            if (sd.contains("resets_at") && sd["resets_at"].is_string()) {
                struct tm local_t;
                if (parse_iso8601(sd["resets_at"].get<std::string>().c_str(), &local_t)) {
                    format_datetime(&local_t, ud.seven_day.reset_str, sizeof(ud.seven_day.reset_str));
                }
            }
        }
    }

    // extra_usage
    if (j.contains("extra_usage") && j["extra_usage"].is_object()) {
        auto& eu = j["extra_usage"];
        if (eu.contains("is_enabled") && eu["is_enabled"].get<bool>()) {
            ud.extra.enabled = true;
            if (eu.contains("utilization") && !eu["utilization"].is_null())
                ud.extra.utilization = eu["utilization"].get<double>();
            if (eu.contains("used_credits") && !eu["used_credits"].is_null())
                ud.extra.used_credits = eu["used_credits"].get<double>() / 100.0;
            if (eu.contains("monthly_limit") && !eu["monthly_limit"].is_null())
                ud.extra.monthly_limit = eu["monthly_limit"].get<double>() / 100.0;

            // reset date from resets_at field, fallback to first of next month
            if (eu.contains("resets_at") && eu["resets_at"].is_string()) {
                struct tm local_t;
                if (parse_iso8601(eu["resets_at"].get<std::string>().c_str(), &local_t)) {
                    format_date_short(&local_t, ud.extra.reset_str, sizeof(ud.extra.reset_str));
                }
            }
            if (ud.extra.reset_str[0] == '\0') {
                // fallback: first of next month
                time_t now = time(nullptr);
                struct tm local_t;
                localtime_s(&local_t, &now);
                local_t.tm_mon += 1;
                if (local_t.tm_mon > 11) { local_t.tm_mon = 0; local_t.tm_year++; }
                local_t.tm_mday = 1;
                format_date_short(&local_t, ud.extra.reset_str, sizeof(ud.extra.reset_str));
            }
        }
    }

    ud.loaded = ud.five_hour.valid || ud.seven_day.valid;
    return ud;
}

// --- Main ---

int main() {
    LARGE_INTEGER freq, t_start;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t_start);

    // Enable UTF-8 output and virtual terminal processing
    SetConsoleOutputCP(CP_UTF8);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(hOut, &mode)) {
        SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    // Read all stdin
    std::string input;
    {
        char buf[4096];
        while (size_t n = fread(buf, 1, sizeof(buf), stdin)) {
            input.append(buf, n);
        }
    }

    if (input.empty()) {
        fputs("Claude", stdout);
        return 0;
    }

    json j;
    try {
        j = json::parse(input);
    } catch (...) {
        fputs("Claude | parse error", stdout);
        return 0;
    }

    // --- Parse token info ---
    TokenInfo ti = {};
    ti.context_size = 200000; // default

    if (j.contains("context_window") && j["context_window"].is_object()) {
        auto& cw = j["context_window"];
        if (cw.contains("context_window_size"))
            ti.context_size = cw["context_window_size"].get<int>();
        if (cw.contains("current_usage") && cw["current_usage"].is_object()) {
            auto& cu = cw["current_usage"];
            if (cu.contains("input_tokens")) ti.input_tokens = cu["input_tokens"].get<int>();
            if (cu.contains("cache_creation_input_tokens")) ti.cache_create = cu["cache_creation_input_tokens"].get<int>();
            if (cu.contains("cache_read_input_tokens")) ti.cache_read = cu["cache_read_input_tokens"].get<int>();
        }
    }

    ti.total_used = ti.input_tokens + ti.cache_create + ti.cache_read;
    if (ti.context_size > 0) {
        ti.pct_used = (int)round(ti.total_used * 100.0 / ti.context_size);
    }
    ti.pct_remain = 100 - ti.pct_used;

    // Model name
    std::string model_name = "Claude";
    if (j.contains("model") && j["model"].is_object() && j["model"].contains("display_name")) {
        model_name = j["model"]["display_name"].get<std::string>();
    }

    // --- Fetch usage data ---
    UsageData usage = {};
    std::string cache_path = get_cache_path();

    if (!cache_path.empty()) {
        double cache_age = get_cache_age(cache_path);
        bool cache_fresh = (cache_age >= 0.0 && cache_age < 60.0);

        if (cache_fresh) {
            // use cache
            try {
                std::string cache_data = read_file(cache_path);
                if (!cache_data.empty()) {
                    usage = parse_usage(json::parse(cache_data));
                }
            } catch (...) {
                cache_fresh = false;
            }
        }

        if (!cache_fresh) {
            // fetch from API
            std::string creds_path = get_creds_path();
            if (!creds_path.empty()) {
                try {
                    std::string creds_data = read_file(creds_path);
                    if (!creds_data.empty()) {
                        auto creds = json::parse(creds_data);
                        std::string token;
                        if (creds.contains("claudeAiOauth") && creds["claudeAiOauth"].contains("accessToken")) {
                            token = creds["claudeAiOauth"]["accessToken"].get<std::string>();
                        }
                        if (!token.empty()) {
                            std::string resp = fetch_usage(token);
                            if (!resp.empty()) {
                                write_file(cache_path, resp);
                                usage = parse_usage(json::parse(resp));
                            }
                        }
                    }
                } catch (...) {}
            }

            // fallback to stale cache
            if (!usage.loaded && cache_age >= 0.0) {
                try {
                    std::string cache_data = read_file(cache_path);
                    if (!cache_data.empty()) {
                        usage = parse_usage(json::parse(cache_data));
                    }
                } catch (...) {}
            }
        }
    }

    // --- Format output ---
    std::string out;
    out.reserve(1024);

    // Formatted token strings
    char used_str[16], total_str[16], used_comma[32], remain_comma[32];
    format_tokens(ti.total_used, used_str, sizeof(used_str));
    format_tokens(ti.context_size, total_str, sizeof(total_str));
    format_comma(ti.total_used, used_comma, sizeof(used_comma));
    format_comma(ti.context_size - ti.total_used, remain_comma, sizeof(remain_comma));

    // LINE 1: Model | tokens used/total | % used <count> | % remain <count>
    out += BLUE; out += model_name; out += RESET;
    out += " "; out += DIM; out += "|"; out += RESET; out += " ";
    out += ORANGE; out += used_str; out += " / "; out += total_str; out += RESET;
    out += " "; out += DIM; out += "|"; out += RESET; out += " ";

    char pct_buf[16];
    snprintf(pct_buf, sizeof(pct_buf), "%d", ti.pct_used);
    out += GREEN; out += pct_buf; out += "% used "; out += ORANGE; out += used_comma; out += RESET;
    out += " "; out += DIM; out += "|"; out += RESET; out += " ";

    snprintf(pct_buf, sizeof(pct_buf), "%d", ti.pct_remain);
    out += CYAN; out += pct_buf; out += "% remain "; out += BLUE; out += remain_comma; out += RESET;

    // LINE 2 & 3: Usage bars and resets
    if (usage.loaded) {
        constexpr int BAR_WIDTH = 10;
        constexpr int COL1W = 23;
        constexpr int COL2W = 22;

        // --- Line 2: bars ---
        out += "\n";

        // col1: current
        int fh_pct = (int)round(usage.five_hour.utilization);
        std::string col1_bar;
        col1_bar += WHITE; col1_bar += "current:"; col1_bar += RESET; col1_bar += " ";
        build_bar(col1_bar, fh_pct, BAR_WIDTH);
        char tmp[16]; snprintf(tmp, sizeof(tmp), " %d%%", fh_pct);
        col1_bar += " "; col1_bar += CYAN; col1_bar += tmp + 1; col1_bar += RESET;
        int col1_vis = 9 + BAR_WIDTH + 1 + (int)strlen(tmp + 1); // "current: " + bar + " " + "XX%"
        pad_to(col1_bar, col1_vis, COL1W);
        out += col1_bar;

        out += " "; out += DIM; out += "|"; out += RESET; out += " ";

        // col2: weekly
        int sd_pct = (int)round(usage.seven_day.utilization);
        std::string col2_bar;
        col2_bar += WHITE; col2_bar += "weekly:"; col2_bar += RESET; col2_bar += " ";
        build_bar(col2_bar, sd_pct, BAR_WIDTH);
        snprintf(tmp, sizeof(tmp), " %d%%", sd_pct);
        col2_bar += " "; col2_bar += CYAN; col2_bar += tmp + 1; col2_bar += RESET;
        int col2_vis = 8 + BAR_WIDTH + 1 + (int)strlen(tmp + 1);
        pad_to(col2_bar, col2_vis, COL2W);
        out += col2_bar;

        // col3: extra (optional)
        if (usage.extra.enabled) {
            out += " "; out += DIM; out += "|"; out += RESET; out += " ";
            int ex_pct = (int)round(usage.extra.utilization);
            out += WHITE; out += "extra:"; out += RESET; out += " ";
            build_bar(out, ex_pct, BAR_WIDTH);
            char money[32];
            snprintf(money, sizeof(money), " $%.2f/$%.2f", usage.extra.used_credits, usage.extra.monthly_limit);
            out += " "; out += CYAN; out += money + 1; out += RESET;
        }

        // --- Line 3: resets ---
        out += "\n";

        // col1: current reset
        std::string col1_reset;
        col1_reset += WHITE; col1_reset += "resets "; col1_reset += usage.five_hour.reset_str; col1_reset += RESET;
        int col1r_vis = 7 + (int)strlen(usage.five_hour.reset_str);
        pad_to(col1_reset, col1r_vis, COL1W);
        out += col1_reset;

        out += " "; out += DIM; out += "|"; out += RESET; out += " ";

        // col2: weekly reset
        std::string col2_reset;
        col2_reset += WHITE; col2_reset += "resets "; col2_reset += usage.seven_day.reset_str; col2_reset += RESET;
        int col2r_vis = 7 + (int)strlen(usage.seven_day.reset_str);
        pad_to(col2_reset, col2r_vis, COL2W);
        out += col2_reset;

        // col3: extra reset (optional)
        if (usage.extra.enabled) {
            out += " "; out += DIM; out += "|"; out += RESET; out += " ";
            out += WHITE; out += "resets "; out += usage.extra.reset_str; out += RESET;
        }
    }

    // Elapsed time
    LARGE_INTEGER t_end;
    QueryPerformanceCounter(&t_end);
    double elapsed_ms = (t_end.QuadPart - t_start.QuadPart) * 1000.0 / freq.QuadPart;
    char elapsed_buf[32];
    snprintf(elapsed_buf, sizeof(elapsed_buf), "%.1fms", elapsed_ms);
    out += " "; out += DIM; out += "|"; out += RESET; out += " ";
    out += DIM; out += elapsed_buf; out += RESET;

    // Single write to stdout
    fwrite(out.data(), 1, out.size(), stdout);
    return 0;
}
