#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <new>
#include <stdio.h>
#include <stdexcept>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <mutex>
#include <numeric>
#include <random>
#include <limits>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")

namespace {
constexpr int COLS = 10;
constexpr int ROWS = 20;
constexpr UINT WM_APP_LOG = WM_APP + 1;
constexpr UINT WM_APP_REGION = WM_APP + 2;
constexpr UINT WM_APP_FINISHED = WM_APP + 3;
constexpr UINT WM_APP_TRAIN_STATS = WM_APP + 4;
constexpr int ID_WINDOW = 1001;
constexpr int ID_REFRESH = 1002;
constexpr int ID_SELECT = 1003;
constexpr int ID_TEST = 1004;
constexpr int ID_START = 1005;
constexpr int ID_STOP = 1006;
constexpr int ID_THRESHOLD = 1007;
constexpr int ID_PREVIEW = 1008;
constexpr int ID_LOG = 1009;
constexpr int ID_REGION = 1010;
constexpr int ID_STATUS = 1011;
constexpr int ID_HELP = 1012;
constexpr int ID_SCORE = 1013;
constexpr int ID_SUBMIT_SCORE = 1014;
constexpr int ID_LEARNING_RATE = 1015;
constexpr int ID_EPSILON = 1016;
constexpr int ID_TEMPERATURE = 1017;
constexpr int ID_RESET_MODEL = 1018;
constexpr int ID_TRAIN_STATS = 1019;
constexpr int HOTKEY_STOP = 1;

struct Cell { int x{}, y{}; };
struct Rgb { int r{}, g{}, b{}; };
struct Pixel { uint8_t b{}, g{}, r{}, a{}; };
struct Rect { int left{}, top{}, width{}, height{}; };

static HINSTANCE g_instance{};
static HWND g_mainWindow{};
static int g_virtualLeft{}, g_virtualTop{};
static POINT g_selectStart{};
static POINT g_selectCurrent{};
static bool g_selectDragging{};

std::wstring Format(const wchar_t* fmt, ...) {
    wchar_t buffer[1024]{};
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buffer, _countof(buffer), _TRUNCATE, fmt, args);
    va_end(args);
    return buffer;
}

void PostLog(HWND hwnd, const std::wstring& message) {
    if (!IsWindow(hwnd)) return;
    auto* copy = new (std::nothrow) std::wstring(message);
    if (copy && !PostMessageW(hwnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
}

std::vector<Cell> Normalize(std::vector<Cell> cells) {
    if (cells.empty()) return cells;
    int minX = cells.front().x, minY = cells.front().y;
    for (const auto& c : cells) { minX = (std::min)(minX, c.x); minY = (std::min)(minY, c.y); }
    for (auto& c : cells) { c.x -= minX; c.y -= minY; }
    std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) {
        return a.y == b.y ? a.x < b.x : a.y < b.y;
    });
    return cells;
}

std::string ShapeKey(const std::vector<Cell>& cells) {
    std::string key;
    for (const auto& c : Normalize(cells)) {
        key += std::to_string(c.x); key += ','; key += std::to_string(c.y); key += ';';
    }
    return key;
}

std::unordered_map<char, std::vector<std::vector<Cell>>> g_rotations;
std::unordered_map<std::string, std::pair<char, int>> g_shapeLookup;

std::vector<Cell> Rotate(const std::vector<Cell>& shape) {
    std::vector<Cell> out;
    out.reserve(shape.size());
    for (const auto& c : shape) out.push_back({ c.y, -c.x });
    return Normalize(std::move(out));
}

void InitShapes() {
    const std::vector<std::pair<char, std::vector<Cell>>> bases = {
        {'I', {{0,1},{1,1},{2,1},{3,1}}},
        {'O', {{0,0},{1,0},{0,1},{1,1}}},
        {'T', {{1,0},{0,1},{1,1},{2,1}}},
        {'S', {{1,0},{2,0},{0,1},{1,1}}},
        {'Z', {{0,0},{1,0},{1,1},{2,1}}},
        {'J', {{0,0},{0,1},{1,1},{2,1}}},
        {'L', {{2,0},{0,1},{1,1},{2,1}}}
    };
    for (const auto& entry : bases) {
        char name = entry.first;
        std::vector<Cell> current = Normalize(entry.second);
        auto& rotations = g_rotations[name];
        for (int i = 0; i < 4; ++i) {
            std::string key = ShapeKey(current);
            bool duplicate = false;
            for (const auto& old : rotations) if (ShapeKey(old) == key) duplicate = true;
            if (!duplicate) {
                int index = static_cast<int>(rotations.size());
                rotations.push_back(current);
                g_shapeLookup[key] = {name, index};
            }
            current = Rotate(current);
        }
    }
}

struct Candidate {
    char name{};
    int rotation{};
    std::vector<Cell> cells;
    int minX{}, minY{};
    double centerX{}, centerY{};
};

struct VisionResult {
    bool occupied[ROWS][COLS]{};
    Rgb colors[ROWS][COLS]{};
    Candidate active{};
    bool hasActive{};
    Rgb background{};
    int occupiedCount{};
};

struct CapturedImage {
    int width{}, height{};
    std::vector<Pixel> pixels;
};

bool CaptureScreenRect(const Rect& rect, CapturedImage& out, std::wstring& error) {
    if (rect.width < 80 || rect.height < 160 || rect.width > 10000 || rect.height > 10000) {
        error = L"棋盘区域尺寸不合理，请重新框选完整的 10×20 棋盘。";
        return false;
    }
    HDC screen = GetDC(nullptr);
    if (!screen) { error = L"无法访问桌面画面。"; return false; }
    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = rect.width;
    info.bmiHeader.biHeight = -rect.height; // top-down DIB
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!memory || !bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        ReleaseDC(nullptr, screen);
        error = L"创建屏幕截图缓冲区失败。";
        return false;
    }
    HGDIOBJ old = SelectObject(memory, bitmap);
    BOOL copied = BitBlt(memory, 0, 0, rect.width, rect.height, screen,
                         rect.left, rect.top, SRCCOPY | CAPTUREBLT);
    if (copied) {
        out.width = rect.width;
        out.height = rect.height;
        size_t count = static_cast<size_t>(rect.width) * rect.height;
        out.pixels.resize(count);
        std::memcpy(out.pixels.data(), bits, count * sizeof(Pixel));
    }
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    if (!copied) { error = L"截取棋盘画面失败。请确认游戏不是独占全屏。"; return false; }
    return true;
}

int Median(std::vector<int>& v) {
    if (v.empty()) return 0;
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

int ColorDistance(const Rgb& a, const Rgb& b) {
    int dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
    return static_cast<int>(std::sqrt(static_cast<double>(dr*dr + dg*dg + db*db)));
}

VisionResult Analyze(const CapturedImage& image, int threshold, int spawnRows = 7) {
    VisionResult result{};
    const double cw = static_cast<double>(image.width) / COLS;
    const double ch = static_cast<double>(image.height) / ROWS;
    int buckets[4096]{};
    int bucketIds[ROWS][COLS]{};
    for (int y = 0; y < ROWS; ++y) for (int x = 0; x < COLS; ++x) {
        int x0 = (std::max)(0, static_cast<int>((x + 0.27) * cw));
        int x1 = (std::min)(image.width, static_cast<int>((x + 0.73) * cw));
        int y0 = (std::max)(0, static_cast<int>((y + 0.27) * ch));
        int y1 = (std::min)(image.height, static_cast<int>((y + 0.73) * ch));
        std::vector<int> rs, gs, bs;
        for (int py = y0; py < y1; py += 2) for (int px = x0; px < x1; px += 2) {
            const Pixel& p = image.pixels[static_cast<size_t>(py) * image.width + px];
            rs.push_back(p.r); gs.push_back(p.g); bs.push_back(p.b);
        }
        Rgb color{Median(rs), Median(gs), Median(bs)};
        result.colors[y][x] = color;
        int bucket = ((color.r >> 4) << 8) | ((color.g >> 4) << 4) | (color.b >> 4);
        bucketIds[y][x] = bucket;
        ++buckets[bucket];
    }
    int commonBucket = 0;
    for (int i = 1; i < 4096; ++i) if (buckets[i] > buckets[commonBucket]) commonBucket = i;
    std::vector<int> baseR, baseG, baseB;
    for (int y = 0; y < ROWS; ++y) for (int x = 0; x < COLS; ++x) {
        if (bucketIds[y][x] == commonBucket) {
            baseR.push_back(result.colors[y][x].r);
            baseG.push_back(result.colors[y][x].g);
            baseB.push_back(result.colors[y][x].b);
        }
    }
    result.background = {Median(baseR), Median(baseG), Median(baseB)};
    for (int y = 0; y < ROWS; ++y) for (int x = 0; x < COLS; ++x) {
        result.occupied[y][x] = ColorDistance(result.colors[y][x], result.background) > threshold;
        if (result.occupied[y][x]) ++result.occupiedCount;
    }

    bool visited[ROWS][COLS]{};
    double bestRank = 1e9;
    const int dx[4] = {1,-1,0,0};
    const int dy[4] = {0,0,1,-1};
    for (int sy = 0; sy < ROWS; ++sy) for (int sx = 0; sx < COLS; ++sx) {
        if (!result.occupied[sy][sx] || visited[sy][sx]) continue;
        const Rgb seed = result.colors[sy][sx];
        std::vector<Cell> component;
        std::vector<Cell> stack{{sx,sy}};
        visited[sy][sx] = true;
        while (!stack.empty()) {
            Cell c = stack.back(); stack.pop_back();
            component.push_back(c);
            for (int k = 0; k < 4; ++k) {
                int nx = c.x + dx[k], ny = c.y + dy[k];
                if (nx < 0 || nx >= COLS || ny < 0 || ny >= ROWS || visited[ny][nx] || !result.occupied[ny][nx]) continue;
                if (ColorDistance(result.colors[ny][nx], seed) <= 92) {
                    visited[ny][nx] = true;
                    stack.push_back({nx,ny});
                }
            }
        }
        if (component.size() != 4) continue;
        auto it = g_shapeLookup.find(ShapeKey(component));
        if (it == g_shapeLookup.end()) continue;
        int minX = COLS, minY = ROWS;
        double sumX = 0, sumY = 0;
        for (const auto& c : component) { minX = (std::min)(minX,c.x); minY = (std::min)(minY,c.y); sumX += c.x; sumY += c.y; }
        if (minY > spawnRows) continue;
        double centerX = sumX / 4.0, centerY = sumY / 4.0;
        double rank = minY + std::abs(centerX - 4.5) * 0.30;
        if (rank < bestRank) {
            bestRank = rank;
            result.hasActive = true;
            result.active.name = it->second.first;
            result.active.rotation = it->second.second;
            result.active.cells = component;
            result.active.minX = minX;
            result.active.minY = minY;
            result.active.centerX = centerX;
            result.active.centerY = centerY;
        }
    }
    return result;
}

using Board = std::array<std::array<int, COLS>, ROWS>;
Board BoardWithoutActive(const VisionResult& v) {
    Board b{};
    for (int y=0;y<ROWS;++y) for (int x=0;x<COLS;++x) b[y][x] = v.occupied[y][x] ? 1 : 0;
    if (v.hasActive) for (const auto& c : v.active.cells) b[c.y][c.x] = 0;
    return b;
}

bool Valid(const Board& board, const std::vector<Cell>& shape, int x, int y) {
    for (const auto& c : shape) {
        int px=x+c.x, py=y+c.y;
        if (px<0 || px>=COLS || py>=ROWS) return false;
        if (py>=0 && board[py][px]) return false;
    }
    return true;
}

bool PlaceAndClear(const Board& board, const std::vector<Cell>& shape, int x, Board& out, int& cleared) {
    int maxY=0; for (const auto& c : shape) maxY=(std::max)(maxY,c.y);
    int y=-maxY-1;
    while (Valid(board,shape,x,y+1)) ++y;
    if (y<0 || !Valid(board,shape,x,y)) return false;
    out=board;
    for (const auto& c : shape) {
        int py=y+c.y;
        if (py<0) return false;
        out[py][x+c.x]=1;
    }
    Board compact{};
    int write=ROWS-1;
    for (int read=ROWS-1;read>=0;--read) {
        bool full=true;
        for (int col=0;col<COLS;++col) if (!out[read][col]) { full=false; break; }
        if (!full) compact[write--]=out[read];
    }
    cleared=write+1;
    out=compact;
    return true;
}

constexpr size_t FEATURE_COUNT = 8;

struct Features {
    std::array<double, FEATURE_COUNT> value{};
};

struct Move { int rotation{}, x{}; double score{-1e30}; };
struct ActionCandidate {
    Move move{};
    Features features{};
    int linesCleared{};
};
struct TrainingExperience {
    std::array<double, FEATURE_COUNT> gradient{};
};
struct PolicyDecision {
    Move move{};
    TrainingExperience experience{};
    int predictedLines{};
};

Features ExtractFeatures(const Board& board, int linesCleared) {
    int heights[COLS]{};
    int holes = 0;
    int aggregate = 0;
    int bumpiness = 0;
    int maxHeight = 0;
    int wells = 0;
    int rowTransitions = 0;
    int colTransitions = 0;

    for (int x = 0; x < COLS; ++x) {
        int first = ROWS;
        for (int y = 0; y < ROWS; ++y) {
            if (board[y][x]) { first = y; break; }
        }
        heights[x] = ROWS - first;
        aggregate += heights[x];
        maxHeight = (std::max)(maxHeight, heights[x]);
        if (first < ROWS) {
            for (int y = first; y < ROWS; ++y) if (!board[y][x]) ++holes;
        }
    }
    for (int x = 0; x < COLS - 1; ++x) bumpiness += std::abs(heights[x] - heights[x + 1]);

    for (int x = 0; x < COLS; ++x) {
        int left = (x == 0) ? ROWS : heights[x - 1];
        int right = (x == COLS - 1) ? ROWS : heights[x + 1];
        int floor = (std::min)(left, right);
        if (floor > heights[x]) wells += floor - heights[x];
    }
    for (int y = 0; y < ROWS; ++y) {
        int previous = 1; // wall
        for (int x = 0; x < COLS; ++x) {
            int current = board[y][x] ? 1 : 0;
            if (current != previous) ++rowTransitions;
            previous = current;
        }
        if (previous == 0) ++rowTransitions; // right wall
    }
    for (int x = 0; x < COLS; ++x) {
        int previous = 1; // ceiling
        for (int y = 0; y < ROWS; ++y) {
            int current = board[y][x] ? 1 : 0;
            if (current != previous) ++colTransitions;
            previous = current;
        }
        if (previous == 0) ++colTransitions; // floor
    }

    Features f;
    f.value[0] = static_cast<double>(aggregate) / 200.0;
    f.value[1] = static_cast<double>(holes) / 40.0;
    f.value[2] = static_cast<double>(bumpiness) / 40.0;
    f.value[3] = static_cast<double>(maxHeight) / 20.0;
    f.value[4] = static_cast<double>(wells) / 80.0;
    f.value[5] = static_cast<double>(rowTransitions) / 200.0;
    f.value[6] = static_cast<double>(colTransitions) / 200.0;
    f.value[7] = static_cast<double>(linesCleared) / 4.0;
    return f;
}

std::vector<ActionCandidate> EnumerateActions(const Board& board, char piece) {
    std::vector<ActionCandidate> candidates;
    auto it = g_rotations.find(piece);
    if (it == g_rotations.end()) return candidates;
    for (int r = 0; r < static_cast<int>(it->second.size()); ++r) {
        const auto& shape = it->second[r];
        int minX = COLS, maxX = 0;
        for (const auto& c : shape) { minX = (std::min)(minX, c.x); maxX = (std::max)(maxX, c.x); }
        for (int x = -minX; x < COLS - maxX; ++x) {
            Board next{};
            int lines = 0;
            if (!PlaceAndClear(board, shape, x, next, lines)) continue;
            ActionCandidate candidate;
            candidate.move.rotation = r;
            candidate.move.x = x;
            candidate.linesCleared = lines;
            candidate.features = ExtractFeatures(next, lines);
            candidates.push_back(std::move(candidate));
        }
    }
    return candidates;
}

struct TrainerSnapshot {
    std::array<double, FEATURE_COUNT> weights{};
    uint64_t games{};
    double averageScore{};
    int bestScore{};
    double lastAdvantage{};
    size_t pendingActions{};
};

class PolicyTrainer {
public:
    PolicyTrainer() { ResetUnlocked(); }

    std::array<double, FEATURE_COUNT> GetWeights() const {
        std::lock_guard<std::mutex> guard(mutex_);
        return weights_;
    }

    void AddExperience(const TrainingExperience& experience) {
        std::lock_guard<std::mutex> guard(mutex_);
        pending_.push_back(experience);
    }

    bool SubmitScore(int score, double learningRate, double& advantageOut, size_t& samplesOut, std::wstring& message) {
        if (score < 0 || score > 100000000) {
            message = L"分数范围无效，请输入 0 到 100000000 之间的整数。";
            return false;
        }
        std::lock_guard<std::mutex> guard(mutex_);
        if (pending_.empty()) {
            message = L"本局没有可训练的动作样本。请先让 AI 完成至少一个落块，再提交本局分数。";
            return false;
        }
        samplesOut = pending_.size();
        const bool baselineEpisode = (games_ == 0);
        double advantage = 0.0;
        if (!baselineEpisode) {
            const double baseline = (std::max)(500.0, averageScore_);
            const double scale = (std::max)(2500.0, baseline * 0.35);
            const double rawAdvantage = (static_cast<double>(score) - baseline) / scale;
            advantage = (std::max)(-2.0, (std::min)(2.0, rawAdvantage));

            std::array<double, FEATURE_COUNT> meanGradient{};
            for (const auto& e : pending_) {
                for (size_t i = 0; i < FEATURE_COUNT; ++i) meanGradient[i] += e.gradient[i];
            }
            const double count = static_cast<double>(pending_.size());
            for (size_t i = 0; i < FEATURE_COUNT; ++i) {
                meanGradient[i] /= count;
                weights_[i] += learningRate * advantage * meanGradient[i] * 2.0;
                weights_[i] = (std::max)(-20.0, (std::min)(20.0, weights_[i]));
            }
        }
        advantageOut = advantage;

        if (baselineEpisode) averageScore_ = static_cast<double>(score);
        else averageScore_ = averageScore_ * 0.80 + static_cast<double>(score) * 0.20;
        bestScore_ = (std::max)(bestScore_, score);
        ++games_;
        lastAdvantage_ = advantage;
        pending_.clear();
        if (baselineEpisode) {
            message = Format(L"首局基准已建立：%d 分；收集样本 %llu。下一局起会按成绩优势更新策略权重。",
                score, static_cast<unsigned long long>(samplesOut));
        } else {
            message = Format(L"成绩已记录：%d 分；样本 %llu；优势值 %+.3f；模型权重已更新。",
                score, static_cast<unsigned long long>(samplesOut), advantage);
        }
        return true;
    }

    void Reset() {
        std::lock_guard<std::mutex> guard(mutex_);
        ResetUnlocked();
    }

    TrainerSnapshot Snapshot() const {
        std::lock_guard<std::mutex> guard(mutex_);
        TrainerSnapshot s;
        s.weights = weights_;
        s.games = games_;
        s.averageScore = averageScore_;
        s.bestScore = bestScore_;
        s.lastAdvantage = lastAdvantage_;
        s.pendingActions = pending_.size();
        return s;
    }

    void Load(const std::wstring& path) {
        std::lock_guard<std::mutex> guard(mutex_);
        ResetUnlocked();
        for (size_t i = 0; i < FEATURE_COUNT; ++i) {
            wchar_t key[32]{}; _snwprintf_s(key, _countof(key), _TRUNCATE, L"Weight%llu", static_cast<unsigned long long>(i));
            wchar_t value[64]{};
            GetPrivateProfileStringW(L"PolicyModel", key, L"", value, _countof(value), path.c_str());
            if (value[0]) weights_[i] = std::wcstod(value, nullptr);
        }
        games_ = static_cast<uint64_t>(GetPrivateProfileIntW(L"PolicyModel", L"Games", 0, path.c_str()));
        bestScore_ = GetPrivateProfileIntW(L"PolicyModel", L"BestScore", 0, path.c_str());
        wchar_t avg[64]{}; GetPrivateProfileStringW(L"PolicyModel", L"AverageScore", L"0", avg, _countof(avg), path.c_str());
        averageScore_ = std::wcstod(avg, nullptr);
        wchar_t adv[64]{}; GetPrivateProfileStringW(L"PolicyModel", L"LastAdvantage", L"0", adv, _countof(adv), path.c_str());
        lastAdvantage_ = std::wcstod(adv, nullptr);
    }

    void Save(const std::wstring& path) const {
        TrainerSnapshot s = Snapshot();
        WritePrivateProfileStringW(L"PolicyModel", L"Games", std::to_wstring(s.games).c_str(), path.c_str());
        WritePrivateProfileStringW(L"PolicyModel", L"BestScore", std::to_wstring(s.bestScore).c_str(), path.c_str());
        WritePrivateProfileStringW(L"PolicyModel", L"AverageScore", std::to_wstring(s.averageScore).c_str(), path.c_str());
        WritePrivateProfileStringW(L"PolicyModel", L"LastAdvantage", std::to_wstring(s.lastAdvantage).c_str(), path.c_str());
        for (size_t i = 0; i < FEATURE_COUNT; ++i) {
            wchar_t key[32]{}; _snwprintf_s(key, _countof(key), _TRUNCATE, L"Weight%llu", static_cast<unsigned long long>(i));
            WritePrivateProfileStringW(L"PolicyModel", key, std::to_wstring(s.weights[i]).c_str(), path.c_str());
        }
    }

private:
    void ResetUnlocked() {
        // 初始权重是可解释的启发式先验；训练会基于实际整局得分改变它们。
        weights_ = {{-1.4, -6.0, -1.1, -1.5, -0.3, -0.4, -0.3, 6.5}};
        games_ = 0;
        averageScore_ = 0.0;
        bestScore_ = 0;
        lastAdvantage_ = 0.0;
        pending_.clear();
    }

    mutable std::mutex mutex_;
    std::array<double, FEATURE_COUNT> weights_{};
    std::vector<TrainingExperience> pending_;
    uint64_t games_{};
    double averageScore_{};
    int bestScore_{};
    double lastAdvantage_{};
};

bool ChoosePolicyAction(const Board& board, char piece, PolicyTrainer& trainer,
                        double epsilon, double temperature, std::mt19937& rng,
                        PolicyDecision& decision) {
    std::vector<ActionCandidate> candidates = EnumerateActions(board, piece);
    if (candidates.empty()) return false;
    const auto weights = trainer.GetWeights();
    temperature = (std::max)(0.05, temperature);
    epsilon = (std::max)(0.0, (std::min)(0.60, epsilon));

    std::vector<double> logits(candidates.size());
    double maxLogit = -std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < candidates.size(); ++i) {
        double value = 0.0;
        for (size_t j = 0; j < FEATURE_COUNT; ++j) value += weights[j] * candidates[i].features.value[j];
        logits[i] = value / temperature;
        maxLogit = (std::max)(maxLogit, logits[i]);
    }
    std::vector<double> softmax(candidates.size());
    double sum = 0.0;
    for (size_t i = 0; i < candidates.size(); ++i) {
        softmax[i] = std::exp((std::max)(-60.0, logits[i] - maxLogit));
        sum += softmax[i];
    }
    if (sum <= 0.0) return false;
    for (double& p : softmax) p /= sum;

    std::array<double, FEATURE_COUNT> expected{};
    for (size_t i = 0; i < candidates.size(); ++i)
        for (size_t j = 0; j < FEATURE_COUNT; ++j)
            expected[j] += softmax[i] * candidates[i].features.value[j];

    std::uniform_real_distribution<double> unit(0.0, 1.0);
    size_t chosen = 0;
    if (unit(rng) < epsilon) {
        std::uniform_int_distribution<size_t> pick(0, candidates.size() - 1);
        chosen = pick(rng);
    } else {
        std::discrete_distribution<size_t> pick(softmax.begin(), softmax.end());
        chosen = pick(rng);
    }

    const double actionProbability = (1.0 - epsilon) * softmax[chosen] + epsilon / static_cast<double>(candidates.size());
    const double gradientScale = ((1.0 - epsilon) * softmax[chosen] / (std::max)(1e-12, actionProbability)) / temperature;
    for (size_t j = 0; j < FEATURE_COUNT; ++j) {
        decision.experience.gradient[j] = gradientScale * (candidates[chosen].features.value[j] - expected[j]);
    }
    decision.move = candidates[chosen].move;
    decision.move.score = logits[chosen];
    decision.predictedLines = candidates[chosen].linesCleared;
    return true;
}

void SleepCheck(const std::atomic<bool>& stop, int milliseconds) {
    int elapsed=0;
    while(elapsed<milliseconds && !stop.load()) { int part=(std::min)(15,milliseconds-elapsed); Sleep(part); elapsed+=part; }
}


bool TapKey(HWND target, WORD vk, int holdMs, std::wstring& error) {
    if (GetAncestor(GetForegroundWindow(), GA_ROOT) != target) {
        error=L"游戏窗口已失去前台焦点，自动操作已停止，避免按键发到其他窗口。";
        return false;
    }
    INPUT input{};
    input.type=INPUT_KEYBOARD;
    input.ki.wVk=vk;
    if (vk==VK_LEFT || vk==VK_RIGHT || vk==VK_UP || vk==VK_DOWN) input.ki.dwFlags=KEYEVENTF_EXTENDEDKEY;
    if (SendInput(1,&input,sizeof(INPUT))!=1) { error=L"发送按键失败；请检查游戏窗口焦点和权限等级。"; return false; }
    Sleep(holdMs);
    input.ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(1,&input,sizeof(INPUT));
    return true;
}

struct AppState {
    HWND hwnd{}, combo{}, regionLabel{}, thresholdEdit{}, logEdit{}, preview{}, startButton{}, stopButton{}, statusLabel{};
    HWND scoreEdit{}, learningRateEdit{}, epsilonEdit{}, temperatureEdit{}, trainingStatsLabel{};
    Rect boardRect{};
    PolicyTrainer trainer;
    std::atomic<bool> stop{false};
    std::atomic<bool> running{false};
    std::thread worker;
    VisionResult previewData{};
    bool hasPreview{};
    std::wstring configPath;
    std::wstring logPath;
    std::wstring modelPath;
    std::wstring trainingCsvPath;
};

int ReadThreshold(AppState* s) {
    wchar_t buf[32]{}; GetWindowTextW(s->thresholdEdit,buf,_countof(buf));
    int value=_wtoi(buf); if(value<10 || value>160)value=48; return value;
}

double ReadDoubleEdit(HWND edit, double fallback, double minimum, double maximum) {
    wchar_t buffer[64]{};
    GetWindowTextW(edit, buffer, _countof(buffer));
    wchar_t* end = nullptr;
    double value = std::wcstod(buffer, &end);
    if (end == buffer || !std::isfinite(value)) return fallback;
    return (std::max)(minimum, (std::min)(maximum, value));
}

void Log(AppState* s, const std::wstring& msg) { PostLog(s->hwnd,msg); }

void BotThread(AppState* s, HWND target, Rect rect, int threshold, double epsilon, double temperature) {
    auto log=[&](const std::wstring& m){Log(s,m);};
    try {
        if(!IsWindow(target)) throw std::runtime_error("所选游戏窗口已关闭。");
        ShowWindow(target,SW_RESTORE);
        SetForegroundWindow(target);
        Sleep(250);
        if(GetAncestor(GetForegroundWindow(),GA_ROOT)!=target) throw std::runtime_error("无法将游戏窗口切换到前台。请先手动点一下游戏窗口，再重新启动自动操作。");
        log(L"自动控制已启动。F8 或界面上的“停止”可紧急停止。请勿切换到其他窗口。");
        DWORD noPieceSince=GetTickCount();
        std::mt19937 rng(static_cast<unsigned int>(GetTickCount() ^ GetCurrentThreadId()));
        while(!s->stop.load()) {
            CapturedImage image; std::wstring capError;
            if(!CaptureScreenRect(rect,image,capError)) throw std::runtime_error("屏幕截图失败：请确认游戏窗口可见且棋盘区域有效。");
            VisionResult vision=Analyze(image,threshold);
            if(!vision.hasActive) {
                if(GetTickCount()-noPieceSince>8000) { log(L"连续 8 秒未识别到出生区的四格方块，已停止。请检查框选区域与识别阈值。"); break; }
                SleepCheck(s->stop,120); continue;
            }
            noPieceSince=GetTickCount();
            Candidate piece=vision.active;
            SleepCheck(s->stop,85); if(s->stop.load())break;
            CapturedImage verifyImage; if(!CaptureScreenRect(rect,verifyImage,capError)) throw std::runtime_error("复核截图失败。");
            VisionResult check=Analyze(verifyImage,threshold);
            if(!check.hasActive || check.active.name!=piece.name || check.active.rotation!=piece.rotation || check.active.minX!=piece.minX) continue;
            piece=check.active;
            Board board=BoardWithoutActive(check);
            PolicyDecision decision;
            if(!ChoosePolicyAction(board,piece.name,s->trainer,epsilon,temperature,rng,decision))
                throw std::runtime_error("策略模型未找到合法落点。棋盘可能已堆到顶部，或识别结果不正确。");
            Move move=decision.move;
            const auto& pieceRotations=g_rotations[piece.name];
            int rotateSteps=(move.rotation-piece.rotation+static_cast<int>(pieceRotations.size()))%static_cast<int>(pieceRotations.size());
            log(Format(L"识别到 %c 型；当前旋转 %d，目标旋转 %d，目标列 %d，评分 %.2f。",piece.name,piece.rotation,move.rotation,move.x,move.score));
            for(int i=0;i<rotateSteps && !s->stop.load();++i) {
                std::wstring err; if(!TapKey(target,VK_UP,42,err)) throw std::runtime_error("旋转按键失败或焦点丢失。");
                SleepCheck(s->stop,42);
            }
            if(s->stop.load())break;
            int currentX=piece.minX;
            if(rotateSteps>0) {
                SleepCheck(s->stop,125); if(s->stop.load())break;
                CapturedImage rotatedImage;
                if(CaptureScreenRect(rect,rotatedImage,capError)) {
                    VisionResult rotated=Analyze(rotatedImage,threshold,9);
                    if(rotated.hasActive && rotated.active.name==piece.name && rotated.active.rotation==move.rotation &&
                       std::abs(rotated.active.centerX-piece.centerX)<3.5) currentX=rotated.active.minX;
                    else log(L"旋转后复核未匹配，使用旋转前列位置估算；特殊踢墙规则可能导致偏差。");
                }
            }
            int delta=move.x-currentX;
            WORD moveKey=delta>0?VK_RIGHT:VK_LEFT;
            for(int i=0;i<std::abs(delta) && !s->stop.load();++i) {
                std::wstring err; if(!TapKey(target,moveKey,34,err)) throw std::runtime_error("移动按键失败或焦点丢失。");
                SleepCheck(s->stop,24);
            }
            if(s->stop.load())break;
            std::wstring err; if(!TapKey(target,VK_SPACE,45,err)) throw std::runtime_error("硬降按键失败或焦点丢失。");
            s->trainer.AddExperience(decision.experience);
            log(Format(L"已执行硬降；训练样本 +1（本局累计 %llu），模型预测消行 %d。",
                static_cast<unsigned long long>(s->trainer.Snapshot().pendingActions), decision.predictedLines));
            PostMessageW(s->hwnd, WM_APP_TRAIN_STATS, 0, 0);
            SleepCheck(s->stop,300);
        }
    } catch(const std::exception& e) {
        int n=MultiByteToWideChar(CP_UTF8,0,e.what(),-1,nullptr,0);
        std::wstring w(n>0?n:1,L'\0');
        if(n>0) { MultiByteToWideChar(CP_UTF8,0,e.what(),-1,w.data(),n); if(!w.empty() && w.back()==L'\0') w.pop_back(); }
        log(L"运行停止："+w);
    } catch(...) { log(L"运行停止：发生未知错误。"); }
    PostMessageW(s->hwnd,WM_APP_FINISHED,0,0);
}

void SaveConfig(AppState* s) {
    WritePrivateProfileStringW(L"Board",L"Left",Format(L"%d",s->boardRect.left).c_str(),s->configPath.c_str());
    WritePrivateProfileStringW(L"Board",L"Top",Format(L"%d",s->boardRect.top).c_str(),s->configPath.c_str());
    WritePrivateProfileStringW(L"Board",L"Width",Format(L"%d",s->boardRect.width).c_str(),s->configPath.c_str());
    WritePrivateProfileStringW(L"Board",L"Height",Format(L"%d",s->boardRect.height).c_str(),s->configPath.c_str());
    wchar_t value[64]{};
    if (s->learningRateEdit) { GetWindowTextW(s->learningRateEdit,value,_countof(value)); WritePrivateProfileStringW(L"Training",L"LearningRate",value,s->configPath.c_str()); }
    if (s->epsilonEdit) { GetWindowTextW(s->epsilonEdit,value,_countof(value)); WritePrivateProfileStringW(L"Training",L"ExplorationRate",value,s->configPath.c_str()); }
    if (s->temperatureEdit) { GetWindowTextW(s->temperatureEdit,value,_countof(value)); WritePrivateProfileStringW(L"Training",L"Temperature",value,s->configPath.c_str()); }
}

void LoadConfig(AppState* s) {
    s->boardRect.left=GetPrivateProfileIntW(L"Board",L"Left",0,s->configPath.c_str());
    s->boardRect.top=GetPrivateProfileIntW(L"Board",L"Top",0,s->configPath.c_str());
    s->boardRect.width=GetPrivateProfileIntW(L"Board",L"Width",0,s->configPath.c_str());
    s->boardRect.height=GetPrivateProfileIntW(L"Board",L"Height",0,s->configPath.c_str());
    wchar_t value[64]{};
    GetPrivateProfileStringW(L"Training",L"LearningRate",L"0.08",value,_countof(value),s->configPath.c_str()); SetWindowTextW(s->learningRateEdit,value);
    GetPrivateProfileStringW(L"Training",L"ExplorationRate",L"15",value,_countof(value),s->configPath.c_str()); SetWindowTextW(s->epsilonEdit,value);
    GetPrivateProfileStringW(L"Training",L"Temperature",L"0.80",value,_countof(value),s->configPath.c_str()); SetWindowTextW(s->temperatureEdit,value);
}

void UpdateRegionLabel(AppState* s) {
    if(s->boardRect.width>0) SetWindowTextW(s->regionLabel,Format(L"棋盘区域：X=%d  Y=%d  W=%d  H=%d",s->boardRect.left,s->boardRect.top,s->boardRect.width,s->boardRect.height).c_str());
    else SetWindowTextW(s->regionLabel,L"棋盘区域：尚未选择");
}

void AppendLog(AppState* s, const std::wstring& message) {
    SYSTEMTIME st{}; GetLocalTime(&st);
    std::wstring line=Format(L"[%02d:%02d:%02d] ",st.wHour,st.wMinute,st.wSecond)+message+L"\r\n";
    if(!s->logPath.empty()) {
        int bytes=WideCharToMultiByte(CP_UTF8,0,line.data(),static_cast<int>(line.size()),nullptr,0,nullptr,nullptr);
        if(bytes>0) {
            std::string utf8(static_cast<size_t>(bytes), '\0');
            WideCharToMultiByte(CP_UTF8,0,line.data(),static_cast<int>(line.size()),utf8.data(),bytes,nullptr,nullptr);
            HANDLE file=CreateFileW(s->logPath.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file!=INVALID_HANDLE_VALUE) { DWORD written=0; WriteFile(file,utf8.data(),static_cast<DWORD>(utf8.size()),&written,nullptr); CloseHandle(file); }
        }
    }
    int len=GetWindowTextLengthW(s->logEdit);
    SendMessageW(s->logEdit,EM_SETSEL,len,len);
    SendMessageW(s->logEdit,EM_REPLACESEL,FALSE,reinterpret_cast<LPARAM>(line.c_str()));
    SendMessageW(s->logEdit,EM_SCROLLCARET,0,0);
}

void UpdateTrainingStats(AppState* s) {
    if (!s->trainingStatsLabel) return;
    const TrainerSnapshot snap = s->trainer.Snapshot();
    std::wstring text = Format(
        L"训练局数：%llu    平均分：%.0f    最高分：%d    待结算动作：%llu    最近优势：%+.3f\r\n"
        L"权重：高度 %.2f | 空洞 %.2f | 起伏 %.2f | 最高列 %.2f | 井 %.2f | 行边界 %.2f | 列边界 %.2f | 消行 %.2f",
        static_cast<unsigned long long>(snap.games), snap.averageScore, snap.bestScore,
        static_cast<unsigned long long>(snap.pendingActions), snap.lastAdvantage,
        snap.weights[0], snap.weights[1], snap.weights[2], snap.weights[3],
        snap.weights[4], snap.weights[5], snap.weights[6], snap.weights[7]);
    SetWindowTextW(s->trainingStatsLabel, text.c_str());
}

void AppendTrainingCsv(AppState* s, int score, double learningRate, double epsilon, double temperature) {
    if (s->trainingCsvPath.empty()) return;
    bool writeHeader = GetFileAttributesW(s->trainingCsvPath.c_str()) == INVALID_FILE_ATTRIBUTES;
    const TrainerSnapshot snap = s->trainer.Snapshot();
    std::string line;
    if (writeHeader) line = "game,score,average_score,best_score,advantage,learning_rate,exploration_rate,temperature,w_height,w_holes,w_bump,w_max_height,w_wells,w_row_transitions,w_col_transitions,w_lines\r\n";
    char buffer[2048]{};
    sprintf_s(buffer, sizeof(buffer), "%llu,%d,%.3f,%d,%.6f,%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\r\n",
        static_cast<unsigned long long>(snap.games), score, snap.averageScore, snap.bestScore,
        snap.lastAdvantage, learningRate, epsilon, temperature,
        snap.weights[0], snap.weights[1], snap.weights[2], snap.weights[3],
        snap.weights[4], snap.weights[5], snap.weights[6], snap.weights[7]);
    line += buffer;
    HANDLE file = CreateFileW(s->trainingCsvPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        CloseHandle(file);
    }
}

void SubmitTrainingScore(AppState* s) {
    if (s->running.load()) {
        MessageBoxW(s->hwnd, L"请先停止自动控制，或等本局结束后再提交最终分数。", L"本局仍在运行", MB_ICONINFORMATION);
        return;
    }
    wchar_t buffer[64]{};
    GetWindowTextW(s->scoreEdit, buffer, _countof(buffer));
    wchar_t* end = nullptr;
    long scoreValue = std::wcstol(buffer, &end, 10);
    if (end == buffer || scoreValue < 0 || scoreValue > 100000000) {
        MessageBoxW(s->hwnd, L"请输入有效的本局最终分数（0–100000000）。", L"分数无效", MB_ICONWARNING);
        return;
    }
    const double learningRate = ReadDoubleEdit(s->learningRateEdit, 0.08, 0.001, 0.50);
    const double epsilon = ReadDoubleEdit(s->epsilonEdit, 15.0, 0.0, 60.0) / 100.0;
    const double temperature = ReadDoubleEdit(s->temperatureEdit, 0.80, 0.05, 5.0);
    double advantage = 0.0;
    size_t samples = 0;
    std::wstring message;
    if (!s->trainer.SubmitScore(static_cast<int>(scoreValue), learningRate, advantage, samples, message)) {
        MessageBoxW(s->hwnd, message.c_str(), L"暂时无法训练", MB_ICONINFORMATION);
        return;
    }
    s->trainer.Save(s->modelPath);
    AppendTrainingCsv(s, static_cast<int>(scoreValue), learningRate, epsilon, temperature);
    AppendLog(s, message);
    AppendLog(s, Format(L"学习率 %.3f；探索率 %.1f%%；温度 %.2f。模型和训练记录已保存。",
        learningRate, epsilon * 100.0, temperature));
    SetWindowTextW(s->scoreEdit, L"0");
    UpdateTrainingStats(s);
}

void ResetTrainingModel(AppState* s) {
    if (s->running.load()) {
        MessageBoxW(s->hwnd, L"请先停止自动控制，再重置模型。", L"模型正在使用", MB_ICONINFORMATION);
        return;
    }
    if (MessageBoxW(s->hwnd, L"这会清除已学习权重、成绩统计和未结算样本，并恢复初始策略。是否继续？",
        L"重置训练模型", MB_YESNO | MB_ICONWARNING) != IDYES) return;
    s->trainer.Reset();
    s->trainer.Save(s->modelPath);
    UpdateTrainingStats(s);
    AppendLog(s, L"模型已恢复初始权重；历史 CSV 不会删除。可从新的一局重新训练。");
}

void PaintPreview(HWND hwnd, AppState* s) {
    PAINTSTRUCT ps{}; HDC dc=BeginPaint(hwnd,&ps);
    RECT rc{}; GetClientRect(hwnd,&rc);
    HBRUSH bg=CreateSolidBrush(RGB(28,30,34)); FillRect(dc,&rc,bg); DeleteObject(bg);
    int pad=8; int cell=(std::min)((rc.right-2*pad)/COLS,(rc.bottom-2*pad)/ROWS);
    int boardW=cell*COLS, boardH=cell*ROWS;
    int ox=(rc.right-boardW)/2, oy=(rc.bottom-boardH)/2;
    HPEN gridPen=CreatePen(PS_SOLID,1,RGB(65,68,74)); HGDIOBJ oldPen=SelectObject(dc,gridPen);
    HGDIOBJ oldBrush=SelectObject(dc,GetStockObject(HOLLOW_BRUSH));
    for(int y=0;y<ROWS;++y)for(int x=0;x<COLS;++x){
        RECT r{ox+x*cell+1,oy+y*cell+1,ox+(x+1)*cell-1,oy+(y+1)*cell-1};
        bool active=false;
        if(s->hasPreview && s->previewData.hasActive) for(const auto& c:s->previewData.active.cells) if(c.x==x&&c.y==y)active=true;
        HBRUSH fill=CreateSolidBrush((s->hasPreview && s->previewData.occupied[y][x]) ? (active?RGB(90,205,135):RGB(92,130,190)) : RGB(42,45,51));
        FillRect(dc,&r,fill); DeleteObject(fill);
        Rectangle(dc,r.left,r.top,r.right,r.bottom);
    }
    SelectObject(dc,oldBrush); SelectObject(dc,oldPen); DeleteObject(gridPen);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(225,228,233));
    std::wstring caption=s->hasPreview?(s->previewData.hasActive?Format(L"当前方块：%c",s->previewData.active.name):L"未识别到当前方块"):L"点击“测试识别”查看棋盘";
    RECT textRc{6,4,rc.right-6,24}; DrawTextW(dc,caption.c_str(),-1,&textRc,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    EndPaint(hwnd,&ps);
}

LRESULT CALLBACK PreviewProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    AppState* s=reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_PAINT && s){PaintPreview(hwnd,s);return 0;}
    return DefWindowProcW(hwnd,msg,wp,lp);
}

LRESULT CALLBACK SelectorProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch(msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(hwnd,&ps); RECT rc{}; GetClientRect(hwnd,&rc);
        HBRUSH black=CreateSolidBrush(RGB(0,0,0)); FillRect(dc,&rc,black); DeleteObject(black);
        SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(255,255,255));
        RECT hint{24,20,rc.right-24,58}; DrawTextW(dc,L"拖动鼠标框选 10 列 × 20 行棋盘内部区域；松开鼠标确认，按 Esc 取消。",-1,&hint,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
        if(g_selectDragging) {
            RECT r{(std::min)(g_selectStart.x,g_selectCurrent.x),(std::min)(g_selectStart.y,g_selectCurrent.y),
                   (std::max)(g_selectStart.x,g_selectCurrent.x),(std::max)(g_selectStart.y,g_selectCurrent.y)};
            HPEN pen=CreatePen(PS_SOLID,3,RGB(255,70,70)); HGDIOBJ oldPen=SelectObject(dc,pen);
            HGDIOBJ oldBrush=SelectObject(dc,GetStockObject(HOLLOW_BRUSH)); Rectangle(dc,r.left,r.top,r.right,r.bottom);
            SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(pen);
            std::wstring dims=Format(L"%d × %d px",r.right-r.left,r.bottom-r.top);
            RECT tr{r.left,r.bottom+5,r.left+200,r.bottom+30}; DrawTextW(dc,dims.c_str(),-1,&tr,DT_LEFT|DT_SINGLELINE);
        }
        EndPaint(hwnd,&ps); return 0;
    }
    case WM_LBUTTONDOWN:
        g_selectStart={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; g_selectCurrent=g_selectStart; g_selectDragging=true; SetCapture(hwnd); InvalidateRect(hwnd,nullptr,TRUE); return 0;
    case WM_MOUSEMOVE:
        if(g_selectDragging){g_selectCurrent={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};InvalidateRect(hwnd,nullptr,TRUE);} return 0;
    case WM_LBUTTONUP:
        if(g_selectDragging){
            g_selectCurrent={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};g_selectDragging=false;ReleaseCapture();
            RECT* r=new RECT{}; r->left=g_virtualLeft+(std::min)(g_selectStart.x,g_selectCurrent.x); r->top=g_virtualTop+(std::min)(g_selectStart.y,g_selectCurrent.y);
            r->right=g_virtualLeft+(std::max)(g_selectStart.x,g_selectCurrent.x); r->bottom=g_virtualTop+(std::max)(g_selectStart.y,g_selectCurrent.y);
            if(r->right-r->left>=80 && r->bottom-r->top>=160) PostMessageW(g_mainWindow,WM_APP_REGION,0,reinterpret_cast<LPARAM>(r)); else delete r;
            DestroyWindow(hwnd);
        } return 0;
    case WM_KEYDOWN: if(wp==VK_ESCAPE){DestroyWindow(hwnd);return 0;} break;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

void StartSelector(AppState* s) {
    g_virtualLeft=GetSystemMetrics(SM_XVIRTUALSCREEN);g_virtualTop=GetSystemMetrics(SM_YVIRTUALSCREEN);
    int width=GetSystemMetrics(SM_CXVIRTUALSCREEN),height=GetSystemMetrics(SM_CYVIRTUALSCREEN);
    g_mainWindow=s->hwnd;
    HWND overlay=CreateWindowExW(WS_EX_TOPMOST|WS_EX_LAYERED|WS_EX_TOOLWINDOW,L"TetrisBoardSelector",L"选择棋盘区域",WS_POPUP,
        g_virtualLeft,g_virtualTop,width,height,nullptr,nullptr,g_instance,nullptr);
    if(!overlay){AppendLog(s,L"无法打开棋盘框选界面。");return;}
    SetLayeredWindowAttributes(overlay,0,105,LWA_ALPHA);
    ShowWindow(overlay,SW_SHOW);SetForegroundWindow(overlay);
    AppendLog(s,L"请拖动鼠标框选完整棋盘；按 Esc 可取消。");
}

BOOL CALLBACK EnumWindowProc(HWND hwnd, LPARAM param) {
    AppState* s=reinterpret_cast<AppState*>(param);
    if(!IsWindowVisible(hwnd)||hwnd==s->hwnd||GetWindow(hwnd,GW_OWNER))return TRUE;
    DWORD pid=0;GetWindowThreadProcessId(hwnd,&pid);if(pid==GetCurrentProcessId())return TRUE;
    int len=GetWindowTextLengthW(hwnd);if(len<2||len>256)return TRUE;
    std::wstring title(static_cast<size_t>(len)+1,L'\0');GetWindowTextW(hwnd,title.data(),len+1);title.resize(len);
    int index=static_cast<int>(SendMessageW(s->combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(title.c_str())));
    if(index>=0)SendMessageW(s->combo,CB_SETITEMDATA,index,reinterpret_cast<LPARAM>(hwnd));
    return TRUE;
}

void RefreshWindows(AppState* s) {
    SendMessageW(s->combo,CB_RESETCONTENT,0,0);
    EnumWindows(EnumWindowProc,reinterpret_cast<LPARAM>(s));
    int count=static_cast<int>(SendMessageW(s->combo,CB_GETCOUNT,0,0));
    AppendLog(s,Format(L"已列出 %d 个可见窗口；请选择俄罗斯方块游戏窗口。",count));
}

HWND SelectedWindow(AppState* s) {
    LRESULT index=SendMessageW(s->combo,CB_GETCURSEL,0,0); if(index==CB_ERR)return nullptr;
    return reinterpret_cast<HWND>(SendMessageW(s->combo,CB_GETITEMDATA,index,0));
}

void TestRecognition(AppState* s) {
    if(s->boardRect.width<=0){MessageBoxW(s->hwnd,L"请先点击“框选棋盘区域”。",L"尚未选择棋盘",MB_ICONWARNING);return;}
    CapturedImage image;std::wstring error;
    if(!CaptureScreenRect(s->boardRect,image,error)){MessageBoxW(s->hwnd,error.c_str(),L"截图失败",MB_ICONERROR);AppendLog(s,error);return;}
    VisionResult result=Analyze(image,ReadThreshold(s));s->previewData=result;s->hasPreview=true;InvalidateRect(s->preview,nullptr,TRUE);
    if(result.hasActive)AppendLog(s,Format(L"识别测试：占用格 %d；当前方块 %c 型，旋转 %d，位置列 %d、行 %d。",result.occupiedCount,result.active.name,result.active.rotation,result.active.minX,result.active.minY));
    else AppendLog(s,Format(L"识别测试：占用格 %d；没有识别到出生区四格方块。请检查框选范围和识别阈值。",result.occupiedCount));}

void StartBot(AppState* s) {
    if(s->running.load())return;
    if(s->worker.joinable())s->worker.join();
    const TrainerSnapshot modelState = s->trainer.Snapshot();
    if (modelState.pendingActions > 0) {
        const std::wstring warning = Format(L"还有上一轮未提交的 %llu 个动作样本。若继续同一局，可以保留；若上一局已结束，应先提交那一局的最终分数。是否仍要启动？",
            static_cast<unsigned long long>(modelState.pendingActions));
        if (MessageBoxW(s->hwnd, warning.c_str(), L"存在未结算训练样本", MB_YESNO | MB_ICONWARNING) != IDYES) return;
    }
    if(s->boardRect.width<=0){MessageBoxW(s->hwnd,L"请先框选棋盘区域。",L"尚未选择棋盘",MB_ICONWARNING);return;}
    HWND target=SelectedWindow(s);
    if(!target||!IsWindow(target)){MessageBoxW(s->hwnd,L"请从窗口列表中选择正在运行的游戏。",L"尚未选择游戏窗口",MB_ICONWARNING);return;}
    TestRecognition(s);
    if(!s->hasPreview || !s->previewData.hasActive){MessageBoxW(s->hwnd,L"尚未识别到当前方块。请调整棋盘框选范围或颜色阈值，再测试一次。",L"识别未通过",MB_ICONWARNING);return;}
    if(MessageBoxW(s->hwnd,L"确认棋盘框选和识别结果正确，并允许程序向游戏窗口发送 ← / → / ↑ / Space？\n\n运行中按 F8 或点击“停止”可紧急停止。",L"确认自动控制",MB_OKCANCEL|MB_ICONWARNING)!=IDOK)return;
    s->stop.store(false);s->running.store(true);
    EnableWindow(s->startButton,FALSE);EnableWindow(s->stopButton,TRUE);SetWindowTextW(s->statusLabel,L"状态：运行中（F8 紧急停止）");
    Rect rect=s->boardRect;int threshold=ReadThreshold(s);
    const double epsilon=ReadDoubleEdit(s->epsilonEdit,15.0,0.0,60.0)/100.0;
    const double temperature=ReadDoubleEdit(s->temperatureEdit,0.80,0.05,5.0);
    SaveConfig(s);
    try { s->worker=std::thread(BotThread,s,target,rect,threshold,epsilon,temperature); }
    catch(...) { s->running.store(false);EnableWindow(s->startButton,TRUE);EnableWindow(s->stopButton,FALSE);SetWindowTextW(s->statusLabel,L"状态：启动失败");MessageBoxW(s->hwnd,L"无法创建自动控制线程。",L"启动失败",MB_ICONERROR); }
}

void StopBot(AppState* s) {
    if(s->running.load()){s->stop.store(true);AppendLog(s,L"已请求停止……");SetWindowTextW(s->statusLabel,L"状态：正在停止");}
}

void CreateUi(AppState* s) {
    HFONT font=static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    auto make=[&](DWORD ex,const wchar_t* cls,const wchar_t* text,DWORD style,int x,int y,int w,int h,int id){
        HWND c=CreateWindowExW(ex,cls,text,WS_CHILD|WS_VISIBLE|style,x,y,w,h,s->hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),g_instance,nullptr);
        if(c)SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);return c;};
    make(0,L"STATIC",L"Tetris Vision Pilot  |  C++ 视觉控制 + 在线强化学习",SS_LEFT,20,14,760,30,0);
    make(0,L"STATIC",L"游戏窗口：",SS_LEFT,20,58,90,24,0);
    s->combo=make(0,L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP,105,54,550,240,ID_WINDOW);
    make(0,L"BUTTON",L"刷新窗口",BS_PUSHBUTTON,665,53,105,28,ID_REFRESH);
    make(0,L"BUTTON",L"框选棋盘区域",BS_PUSHBUTTON,780,53,150,28,ID_SELECT);
    s->regionLabel=make(0,L"STATIC",L"棋盘区域：尚未选择",SS_LEFT,20,95,1000,24,ID_REGION);
    make(0,L"STATIC",L"颜色差阈值：",SS_LEFT,20,130,90,24,0);
    s->thresholdEdit=make(WS_EX_CLIENTEDGE,L"EDIT",L"48",ES_AUTOHSCROLL|ES_NUMBER|WS_TABSTOP,110,126,55,26,ID_THRESHOLD);
    make(0,L"STATIC",L"（建议 35–70；背景与方块颜色越接近，阈值越需要调低）",SS_LEFT,175,130,480,24,0);
    make(0,L"BUTTON",L"测试识别",BS_PUSHBUTTON,20,170,115,34,ID_TEST);
    s->startButton=make(0,L"BUTTON",L"开始自动落块",BS_PUSHBUTTON,145,170,145,34,ID_START);
    s->stopButton=make(0,L"BUTTON",L"停止",BS_PUSHBUTTON,300,170,90,34,ID_STOP);EnableWindow(s->stopButton,FALSE);
    s->statusLabel=make(0,L"STATIC",L"状态：就绪",SS_LEFT,410,176,400,24,ID_STATUS);
    make(0,L"STATIC",L"按键：← 左移　→ 右移　↑ 顺时针旋转　Space 硬降　｜　F8 紧急停止",SS_LEFT,20,215,760,24,ID_HELP);

    // Training controls: reward comes from the real end-of-game score entered by the user.
    make(0,L"STATIC",L"在线强化学习（每局结束后录入实际分数，模型再更新）",SS_LEFT,20,252,800,22,0);
    make(0,L"STATIC",L"本局最终分数：",SS_LEFT,20,284,100,24,0);
    s->scoreEdit=make(WS_EX_CLIENTEDGE,L"EDIT",L"0",ES_AUTOHSCROLL|ES_NUMBER|WS_TABSTOP,120,280,90,27,ID_SCORE);
    make(0,L"BUTTON",L"提交成绩并学习",BS_PUSHBUTTON,225,278,145,32,ID_SUBMIT_SCORE);
    make(0,L"BUTTON",L"重置模型",BS_PUSHBUTTON,380,278,100,32,ID_RESET_MODEL);
    make(0,L"STATIC",L"学习率：",SS_LEFT,20,322,58,24,0);
    s->learningRateEdit=make(WS_EX_CLIENTEDGE,L"EDIT",L"0.08",ES_AUTOHSCROLL,82,318,55,26,ID_LEARNING_RATE);
    make(0,L"STATIC",L"探索率 %：",SS_LEFT,155,322,72,24,0);
    s->epsilonEdit=make(WS_EX_CLIENTEDGE,L"EDIT",L"15",ES_AUTOHSCROLL,230,318,50,26,ID_EPSILON);
    make(0,L"STATIC",L"温度：",SS_LEFT,300,322,48,24,0);
    s->temperatureEdit=make(WS_EX_CLIENTEDGE,L"EDIT",L"0.80",ES_AUTOHSCROLL,350,318,55,26,ID_TEMPERATURE);
    make(0,L"STATIC",L"学习率控制每次更新幅度；探索率控制尝试非当前最优动作的概率；温度控制策略随机性。",SS_LEFT,425,322,625,24,0);
    s->trainingStatsLabel=make(0,L"STATIC",L"模型状态：正在加载……",SS_LEFT,20,354,1030,55,ID_TRAIN_STATS);
    make(0,L"STATIC",L"算法说明：Softmax + ε 探索 + REINFORCE。每局实际分数作为回报，和历史平均分比较后强化/削弱本局动作偏好。",SS_LEFT,20,410,1040,24,0);

    make(0,L"STATIC",L"运行日志",SS_LEFT,20,443,500,22,0);
    s->logEdit=make(WS_EX_CLIENTEDGE,L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL|WS_HSCROLL,20,468,760,410,ID_LOG);
    make(0,L"STATIC",L"棋盘预览（绿：当前方块；蓝：已占用格）",SS_LEFT,805,443,260,22,0);
    s->preview=CreateWindowExW(WS_EX_CLIENTEDGE,L"TetrisPreview",L"",WS_CHILD|WS_VISIBLE,805,468,245,410,s->hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_PREVIEW)),g_instance,nullptr);
    SetWindowLongPtrW(s->preview,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));
    AppendLog(s,L"程序已就绪。请选择游戏窗口、框选棋盘，再测试识别。");
    AppendLog(s,L"训练说明：每次落块产生一个动作样本；整局结束后在“本局最终分数”中录入实际成绩并提交。");
    AppendLog(s,L"算法不是大型神经网络，而是可解释的线性策略模型；界面显示的 8 个权重会根据成绩逐局调整并保存在本地。");
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    AppState* s=reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){auto* cs=reinterpret_cast<CREATESTRUCTW*>(lp);s=static_cast<AppState*>(cs->lpCreateParams);s->hwnd=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));}
    if(!s)return DefWindowProcW(hwnd,msg,wp,lp);
    switch(msg){
    case WM_CREATE:
        CreateUi(s);LoadConfig(s);UpdateRegionLabel(s);s->trainer.Load(s->modelPath);UpdateTrainingStats(s);RefreshWindows(s);
        if(!RegisterHotKey(hwnd,HOTKEY_STOP,MOD_NOREPEAT,VK_F8)) AppendLog(s,L"提示：F8 全局热键注册失败；请使用界面停止按钮，并避免切换窗口。");
        return 0;
    case WM_COMMAND:
        switch(LOWORD(wp)){
        case ID_REFRESH:RefreshWindows(s);return 0;
        case ID_SELECT:StartSelector(s);return 0;
        case ID_TEST:TestRecognition(s);return 0;
        case ID_START:StartBot(s);return 0;
        case ID_STOP:StopBot(s);return 0;
        case ID_SUBMIT_SCORE:SubmitTrainingScore(s);return 0;
        case ID_RESET_MODEL:ResetTrainingModel(s);return 0;
        }break;
    case WM_HOTKEY:if(wp==HOTKEY_STOP)StopBot(s);return 0;
    case WM_APP_LOG:{std::unique_ptr<std::wstring> m(reinterpret_cast<std::wstring*>(lp));if(m)AppendLog(s,*m);return 0;}
    case WM_APP_REGION:{std::unique_ptr<RECT> r(reinterpret_cast<RECT*>(lp));if(r){s->boardRect={r->left,r->top,r->right-r->left,r->bottom-r->top};UpdateRegionLabel(s);SaveConfig(s);AppendLog(s,L"棋盘区域已保存。请确认框选区域正好覆盖 10 列 × 20 行格子内部。");}return 0;}
    case WM_APP_FINISHED:
        if(s->worker.joinable())s->worker.join();
        s->running.store(false);
        EnableWindow(s->startButton,TRUE);EnableWindow(s->stopButton,FALSE);SetWindowTextW(s->statusLabel,L"状态：已停止");AppendLog(s,L"自动控制已结束。若本局已结束，请录入最终分数并提交学习。");UpdateTrainingStats(s);return 0;
    case WM_APP_TRAIN_STATS:UpdateTrainingStats(s);return 0;
    case WM_GETMINMAXINFO:{auto* m=reinterpret_cast<MINMAXINFO*>(lp);m->ptMinTrackSize={1100,930};return 0;}
    case WM_CLOSE:StopBot(s);if(s->worker.joinable())s->worker.join();s->running.store(false);s->trainer.Save(s->modelPath);DestroyWindow(hwnd);return 0;
    case WM_DESTROY:UnregisterHotKey(hwnd,HOTKEY_STOP);PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE, PWSTR,int show) {
    g_instance=instance;
    SetProcessDPIAware();
    InitShapes();
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_STANDARD_CLASSES};InitCommonControlsEx(&controls);
    WNDCLASSEXW previewClass{sizeof(WNDCLASSEXW)};previewClass.lpfnWndProc=PreviewProc;previewClass.hInstance=instance;previewClass.lpszClassName=L"TetrisPreview";previewClass.hCursor=LoadCursor(nullptr,IDC_ARROW);previewClass.hbrBackground=GetSysColorBrush(COLOR_WINDOW);RegisterClassExW(&previewClass);
    WNDCLASSEXW selectorClass{sizeof(WNDCLASSEXW)};selectorClass.lpfnWndProc=SelectorProc;selectorClass.hInstance=instance;selectorClass.lpszClassName=L"TetrisBoardSelector";selectorClass.hCursor=LoadCursor(nullptr,IDC_CROSS);selectorClass.hbrBackground=reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));RegisterClassExW(&selectorClass);
    WNDCLASSEXW mainClass{sizeof(WNDCLASSEXW)};mainClass.lpfnWndProc=MainProc;mainClass.hInstance=instance;mainClass.lpszClassName=L"TetrisVisionPilotMain";mainClass.hCursor=LoadCursor(nullptr,IDC_ARROW);mainClass.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);mainClass.hIcon=LoadIcon(nullptr,IDI_APPLICATION);RegisterClassExW(&mainClass);
    AppState state;
    wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);std::wstring path=exe;size_t slash=path.find_last_of(L"\\/");std::wstring folder=(slash==std::wstring::npos?L".":path.substr(0,slash));state.configPath=folder+L"\\TetrisVisionPilot.ini";state.logPath=folder+L"\\TetrisVisionPilot.log";state.modelPath=folder+L"\\TetrisVisionPilot.model.ini";state.trainingCsvPath=folder+L"\\TetrisVisionPilot-training.csv";
    HWND hwnd=CreateWindowExW(0,L"TetrisVisionPilotMain",L"Tetris Vision Pilot - C++ 视觉自动落块",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN,
        CW_USEDEFAULT,CW_USEDEFAULT,1100,930,nullptr,nullptr,instance,&state);
    if(!hwnd){MessageBoxW(nullptr,Format(L"无法创建主窗口。Windows 错误码：%lu",GetLastError()).c_str(),L"Tetris Vision Pilot 启动失败",MB_ICONERROR);return 1;}
    ShowWindow(hwnd,show);UpdateWindow(hwnd);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    return static_cast<int>(msg.wParam);
}