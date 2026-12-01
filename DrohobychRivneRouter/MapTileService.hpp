#pragma once

#define NOMINMAX
#include <algorithm>
namespace Gdiplus {
    using std::min;
    using std::max;
}

#include <windows.h>
#include <winhttp.h>
#include <ole2.h>
#include <gdiplus.h>

#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ole32.lib")

namespace RouteUI {

    constexpr UINT WM_TILES_UPDATED = WM_APP + 1;

    enum class MapProvider {
        GoogleRoadmap = 0,
        GoogleHybrid = 1,
        OpenStreetMap = 2,
        OfflineScheme = 3
    };

    class MapTileService {
    public:
        void start(HWND notifyHwnd) {
            notifyHwnd_ = notifyHwnd;
            std::error_code ec;
            std::filesystem::create_directories("tile_cache", ec);

            stopping_ = false;
            // 2 фонових потоки для швидкого підвантаження тайлів без блокування інтерфейсу
            for (int i = 0; i < 2; ++i) {
                workers_.emplace_back(&MapTileService::workerLoop, this);
            }
        }

        // Обов'язково викликати ДО GdiplusShutdown()
        void shutdown() {
            {
                std::lock_guard<std::mutex> lock(mtx_);
                stopping_ = true;
                queue_.clear();
            }
            cv_.notify_all();
            for (auto& t : workers_) {
                if (t.joinable()) t.join();
            }
            workers_.clear();

            std::lock_guard<std::mutex> lock(mtx_);
            memoryCache_.clear();
            inFlight_.clear();
        }

        // Повертає готовий тайл із пам'яті або ставить його в чергу завантаження
        std::shared_ptr<Gdiplus::Bitmap> requestTile(MapProvider provider, int z, int x, int y) {
            if (provider == MapProvider::OfflineScheme) return nullptr;

            std::string key = makeKey(provider, z, x, y);
            std::lock_guard<std::mutex> lock(mtx_);

            auto it = memoryCache_.find(key);
            if (it != memoryCache_.end()) {
                return it->second;
            }

            if (inFlight_.find(key) == inFlight_.end()) {
                inFlight_.insert(key);
                // Тримаємо чергу свіжою при швидкому зумі
                if (queue_.size() > 64) {
                    auto old = queue_.front();
                    queue_.pop_front();
                    inFlight_.erase(old.key);
                }
                queue_.push_back({ provider, z, x, y, key });
                cv_.notify_one();
            }
            return nullptr;
        }

        static const wchar_t* attributionText(MapProvider provider) {
            switch (provider) {
            case MapProvider::GoogleRoadmap: return L"© Google Maps";
            case MapProvider::GoogleHybrid:  return L"© Google Satellite";
            case MapProvider::OpenStreetMap: return L"© OpenStreetMap contributors";
            case MapProvider::OfflineScheme: return L"Офлайн-схема графа";
            }
            return L"";
        }

    private:
        struct TileRequest {
            MapProvider provider;
            int z, x, y;
            std::string key;
        };

        HWND notifyHwnd_ = nullptr;
        std::mutex mtx_;
        std::condition_variable cv_;
        std::deque<TileRequest> queue_;
        std::unordered_set<std::string> inFlight_;
        std::unordered_map<std::string, std::shared_ptr<Gdiplus::Bitmap>> memoryCache_;
        std::vector<std::thread> workers_;
        bool stopping_ = false;

        static std::string makeKey(MapProvider p, int z, int x, int y) {
            const char* prefix = "osm";
            if (p == MapProvider::GoogleRoadmap) prefix = "gmap";
            else if (p == MapProvider::GoogleHybrid) prefix = "ghyb";
            return std::string(prefix) + "_" + std::to_string(z) + "_" +
                std::to_string(x) + "_" + std::to_string(y);
        }

        static std::string cacheFilePath(const std::string& key) {
            return "tile_cache/" + key + ".tile";
        }

        static bool readFileBytes(const std::string& path, std::vector<BYTE>& out) {
            std::ifstream fin(path, std::ios::binary | std::ios::ate);
            if (!fin.is_open()) return false;
            auto sz = fin.tellg();
            if (sz <= 100) return false;
            out.resize(static_cast<size_t>(sz));
            fin.seekg(0, std::ios::beg);
            return static_cast<bool>(fin.read(reinterpret_cast<char*>(out.data()), sz));
        }

        static bool downloadTileBytes(const TileRequest& req, std::vector<BYTE>& out) {
            std::wstring host;
            std::wstring path;

            if (req.provider == MapProvider::GoogleRoadmap) {
                host = L"mt1.google.com";
                path = L"/vt/lyrs=m&hl=uk&x=" + std::to_wstring(req.x) +
                    L"&y=" + std::to_wstring(req.y) + L"&z=" + std::to_wstring(req.z);
            }
            else if (req.provider == MapProvider::GoogleHybrid) {
                host = L"mt1.google.com";
                path = L"/vt/lyrs=y&hl=uk&x=" + std::to_wstring(req.x) +
                    L"&y=" + std::to_wstring(req.y) + L"&z=" + std::to_wstring(req.z);
            }
            else {
                host = L"tile.openstreetmap.org";
                path = L"/" + std::to_wstring(req.z) + L"/" +
                    std::to_wstring(req.x) + L"/" + std::to_wstring(req.y) + L".png";
            }

            HINTERNET hSession = WinHttpOpen(
                L"DrohobychRivneRouter/1.0 (EducationalRouteProject)",
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS, 0);
            if (!hSession) return false;

            WinHttpSetTimeouts(hSession, 4000, 4000, 4000, 7000);

            HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
            if (!hConnect) {
                WinHttpCloseHandle(hSession);
                return false;
            }

            HINTERNET hRequest = WinHttpOpenRequest(
                hConnect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
            if (!hRequest) {
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                return false;
            }

            bool ok = false;
            if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, nullptr)) {
                DWORD statusCode = 0;
                DWORD statusSize = sizeof(statusCode);
                WinHttpQueryHeaders(
                    hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

                if (statusCode == 200) {
                    out.clear();
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                        size_t oldSz = out.size();
                        out.resize(oldSz + avail);
                        DWORD read = 0;
                        if (!WinHttpReadData(hRequest, out.data() + oldSz, avail, &read)) break;
                        out.resize(oldSz + read);
                    }
                    ok = (out.size() > 100);
                }
            }

            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return ok;
        }

        // Декодуємо PNG/JPG у швидкий 32bpp буфер без утримання файлових дескрипторів
        static std::shared_ptr<Gdiplus::Bitmap> decodeBitmapFromBytes(const std::vector<BYTE>& bytes) {
            if (bytes.size() < 100) return nullptr;

            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
            if (!hMem) return nullptr;
            void* pMem = GlobalLock(hMem);
            if (!pMem) {
                GlobalFree(hMem);
                return nullptr;
            }
            std::memcpy(pMem, bytes.data(), bytes.size());
            GlobalUnlock(hMem);

            IStream* pStream = nullptr;
            if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, &pStream))) {
                GlobalFree(hMem);
                return nullptr;
            }

            std::unique_ptr<Gdiplus::Bitmap> decoded(Gdiplus::Bitmap::FromStream(pStream));
            std::shared_ptr<Gdiplus::Bitmap> fastBmp;
            if (decoded && decoded->GetLastStatus() == Gdiplus::Ok) {
                UINT w = decoded->GetWidth();
                UINT h = decoded->GetHeight();
                if (w > 0 && h > 0) {
                    fastBmp.reset(new Gdiplus::Bitmap(static_cast<INT>(w), static_cast<INT>(h), PixelFormat32bppPARGB));
                    if (fastBmp->GetLastStatus() == Gdiplus::Ok) {
                        Gdiplus::Graphics g(fastBmp.get());
                        g.DrawImage(decoded.get(), 0, 0, static_cast<INT>(w), static_cast<INT>(h));
                    }
                    else {
                        fastBmp.reset();
                    }
                }
            }
            decoded.reset();
            pStream->Release();
            return fastBmp;
        }

        void workerLoop() {
            while (true) {
                TileRequest req{};
                {
                    std::unique_lock<std::mutex> lock(mtx_);
                    cv_.wait(lock, [&]() { return stopping_ || !queue_.empty(); });
                    if (stopping_) return;
                    req = queue_.back(); // LIFO: спочатку завантажуємо найсвіжіші видимі тайли
                    queue_.pop_back();
                }

                std::vector<BYTE> bytes;
                std::string filePath = cacheFilePath(req.key);

                bool loaded = readFileBytes(filePath, bytes);
                if (!loaded) {
                    if (downloadTileBytes(req, bytes)) {
                        std::ofstream fout(filePath, std::ios::binary);
                        if (fout.is_open()) {
                            fout.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                        }
                        loaded = true;
                    }
                }

                std::shared_ptr<Gdiplus::Bitmap> bmp;
                if (loaded) {
                    bmp = decodeBitmapFromBytes(bytes);
                }

                {
                    std::lock_guard<std::mutex> lock(mtx_);
                    if (stopping_) return;
                    if (bmp) {
                        if (memoryCache_.size() > 260) {
                            memoryCache_.clear(); // Обмежуємо споживання ОЗП
                        }
                        memoryCache_[req.key] = bmp;
                    }
                    inFlight_.erase(req.key);
                }

                if (bmp && notifyHwnd_) {
                    PostMessageW(notifyHwnd_, WM_TILES_UPDATED, 0, 0);
                }
            }
        }
    };

} // namespace RouteUI