#include "OnnxStemModel.h"
#include "StemSpectrum.h"

#if DIG_HAS_ONNX

// ONNX Runtime ohne Link-Abhängigkeit: Die Funktionstabelle holen wir selbst (dlopen + OrtGetApiBase).
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <onnxruntime_session_options_config_keys.h>

#include <dlfcn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace dig
{
    namespace
    {
        bool fileExists (const std::string& path)
        {
            struct stat st {};
            return ::stat (path.c_str(), &st) == 0 && S_ISREG (st.st_mode);
        }

        // ONNX Runtime genau einmal pro Prozess laden; danach bleibt sie geladen (kein dlclose – sicher bei mehreren Instanzen).
        const OrtApi* loadRuntime (const std::string& dylibPath, std::string& error)
        {
            static auto* mutex = new std::mutex();   // nie zerstört (siehe shared())
            static const OrtApi* api = nullptr;
            const std::lock_guard<std::mutex> lock (*mutex);
            if (api != nullptr)
                return api;

            void* handle = ::dlopen (dylibPath.c_str(), RTLD_NOW | RTLD_LOCAL);
            if (handle == nullptr)
            {
                const char* why = ::dlerror();
                error = std::string ("Cannot load ONNX Runtime: ") + (why != nullptr ? why : dylibPath);
                return nullptr;
            }
            using GetApiBase = const OrtApiBase* (*)();
            auto getBase = reinterpret_cast<GetApiBase> (::dlsym (handle, "OrtGetApiBase"));
            const OrtApi* candidate = getBase != nullptr ? getBase()->GetApi (ORT_API_VERSION) : nullptr;
            if (candidate == nullptr)
            {
                error = "Wrong ONNX Runtime (expected version " + std::to_string (ORT_API_VERSION) + ")";
                return nullptr;
            }
            Ort::InitApi (candidate);
            api = candidate;
            return api;
        }
    }

    namespace
    {
        // Speicher für ONNX Runtime. macOS' malloc behält freigegebene große Blöcke im Prozess (gemessen: nach der
        // Trennung blieben 1,3 GB „Malloc Large (empty)“ stehen, sichtbar in der Aktivitätsanzeige der DAW). Große Blöcke
        // holen wir deshalb direkt vom System (mmap). Freigegebene kommen in einen eigenen Vorrat: jeder Abschnitt braucht
        // dieselben Größen wieder (ohne Vorrat 14 % langsamer, frische Seiten). Nach jeder Trennung geht der Vorrat ans
        // System zurück (trim). Kleine Blöcke wie bisher über malloc.
        // Jeder Block hat davor seine Größe stehen; Rückgabe-Adressen sind auf 64 Byte (klein) bzw. eine Seite (groß) ausgerichtet.
        struct ReturningAllocator final : OrtAllocator
        {
            static constexpr size_t kLarge = 1u << 20;   // ab 1 MB direkt vom System
            static constexpr size_t kSmallHeader = 64;
            const OrtMemoryInfo* info = nullptr;

            ReturningAllocator() : OrtAllocator {}
            {
                version = ORT_API_VERSION;
                Alloc = &allocate;
                Reserve = &allocate;
                Free = &release;
                Info = [] (const OrtAllocator* self) { return static_cast<const ReturningAllocator*> (self)->info; };
                Ort::ThrowOnError (Ort::GetApi().CreateCpuMemoryInfo (OrtDeviceAllocator, OrtMemTypeDefault,
                                                                      const_cast<OrtMemoryInfo**> (&info)));
            }

            static size_t pageSize() { static const size_t size = (size_t) ::getpagesize(); return size; }

            // Vorrat freigegebener großer Blöcke (Größe, Basis-Adresse). ONNX Runtime ruft aus mehreren Threads.
            static constexpr size_t kMaxSpare = size_t (2) << 30;   // Sicherheitsgrenze, falls trim ausbleibt
            static std::mutex& spareMutex() { static auto* m = new std::mutex(); return *m; }
            static std::vector<std::pair<size_t, void*>>& spare() { static auto* v = new std::vector<std::pair<size_t, void*>>(); return *v; }
            static size_t& spareBytes() { static size_t bytes = 0; return bytes; }

            static void trim()
            {
                std::vector<std::pair<size_t, void*>> blocks;
                {
                    const std::lock_guard<std::mutex> lock (spareMutex());
                    blocks.swap (spare());
                    spareBytes() = 0;
                }
                for (const auto& [size, base] : blocks)
                    ::munmap (base, size + pageSize());
            }

            static void* ORT_API_CALL allocate (OrtAllocator*, size_t size)
            {
                if (size == 0)
                    return nullptr;
                char* user = nullptr;
                if (size >= kLarge)
                {
                    {
                        const std::lock_guard<std::mutex> lock (spareMutex());
                        auto& blocks = spare();
                        for (auto it = blocks.begin(); it != blocks.end(); ++it)
                            if (it->first == size)
                            {
                                user = static_cast<char*> (it->second) + pageSize();
                                spareBytes() -= size;
                                blocks.erase (it);
                                break;
                            }
                    }
                    if (user != nullptr)
                        return user;   // Größe steht schon davor
                    void* base = ::mmap (nullptr, size + pageSize(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
                    if (base == MAP_FAILED)
                        return nullptr;
                    user = static_cast<char*> (base) + pageSize();
                }
                else
                {
                    void* base = nullptr;
                    if (::posix_memalign (&base, kSmallHeader, size + kSmallHeader) != 0)
                        return nullptr;
                    user = static_cast<char*> (base) + kSmallHeader;
                }
                reinterpret_cast<size_t*> (user)[-1] = size;
                return user;
            }

            static void ORT_API_CALL release (OrtAllocator*, void* p)
            {
                if (p == nullptr)
                    return;
                char* user = static_cast<char*> (p);
                const size_t size = reinterpret_cast<size_t*> (user)[-1];
                if (size >= kLarge)
                {
                    {
                        const std::lock_guard<std::mutex> lock (spareMutex());
                        if (spareBytes() + size <= kMaxSpare)
                        {
                            spare().emplace_back (size, user - pageSize());
                            spareBytes() += size;
                            return;
                        }
                    }
                    ::munmap (user - pageSize(), size + pageSize());
                }
                else
                    std::free (user - kSmallHeader);
            }
        };

        // Einmal pro Umgebung anmelden; die Sitzungen nutzen ihn über „session.use_env_allocators“. Lebt bis Prozessende.
        bool registerReturningAllocator (Ort::Env& env)
        {
            if (const char* off = std::getenv ("DIG_ORT_MALLOC"); off != nullptr && *off != 0)   // Vergleich: wie vor 8.3
                return false;
            auto* allocator = new ReturningAllocator();
            if (OrtStatus* status = Ort::GetApi().RegisterAllocator (env, allocator))
            {
                Ort::GetApi().ReleaseStatus (status);
                return false;
            }
            return true;
        }
    }

    struct OnnxStemModel::Impl
    {
        Ort::Env env { ORT_LOGGING_LEVEL_ERROR, "CrateCat-Stems" };
        Ort::Session session { nullptr };
        Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu (OrtArenaAllocator, OrtMemTypeDefault);
        std::mutex runMutex;   // ein Abschnitt nach dem anderen (mehrere Instanzen teilen sich das Modell)
        std::atomic<bool> accelerated { false };
        std::atomic<bool> upgradeDone { false };   // Core ML fertig oder aufgegeben
        bool returnsMemory = false;                 // ReturningAllocator angemeldet
        std::string modelPath;
        bool envAllocator = false;

        // Schlafen: ohne Sitzung (nur mit runMutex ändern)
        std::atomic<bool> asleep { false };
        std::atomic<int> sleepCount { 0 }, wakeCount { 0 };
        std::chrono::steady_clock::time_point lastUse = std::chrono::steady_clock::now();   // nur mit runMutex
        std::mutex sleeperMutex;
        std::condition_variable sleeperWake;
        bool exiting = false;   // nur mit sleeperMutex

        void startUpgrade();    // Core ML im Hintergrund vorbereiten (nach dem Laden und nach jedem Aufwachen)
        void sleeperLoop();
    };

    namespace
    {
        Ort::SessionOptions makeOptions (bool coreMl, bool envAllocator)
        {
            Ort::SessionOptions options;
            if (envAllocator)
                options.AddConfigEntry (kOrtSessionOptionsConfigUseEnvAllocators, "1");   // ReturningAllocator
            options.SetGraphOptimizationLevel (GraphOptimizationLevel::ORT_ENABLE_ALL);
            options.SetIntraOpNumThreads (OnnxStemModel::kThreads);
            options.SetInterOpNumThreads (1);
            // Ohne Speicher-Pool: Spitze 3,2 statt 5,4 GB bei nur ~5 % mehr Rechenzeit (gemessen, 4.3) – wichtig neben der DAW
            options.DisableCpuMemArena();
            options.DisableMemPattern();
            options.AddConfigEntry (kOrtSessionOptionsConfigAllowIntraOpSpinning, "0");   // nicht leer drehen (CPU für die DAW)
            options.AddConfigEntry (kOrtSessionOptionsConfigAllowInterOpSpinning, "0");
            if (coreMl)
            {
                // Gemessen: ALL 13,3× Echtzeit, CPUAndGPU 7,5×, CPUAndNeuralEngine 6,4×, nur CPU 6,1× – Genauigkeit gleich
                const char* units = std::getenv ("DIG_STEMS_EP");
                options.AppendExecutionProvider ("CoreML", { { "ModelFormat", "MLProgram" },
                                                             { "MLComputeUnits", units != nullptr && *units != 0 ? units : "ALL" },
                                                             { "ModelCacheDirectory", OnnxStemModel::coreMlCacheDirectory() } });
            }
            return options;
        }

        bool coreMlWanted()
        {
            const char* ep = std::getenv ("DIG_STEMS_EP");
            return ep == nullptr || std::string (ep) != "CPU";
        }

        // Der Hintergrund-Thread fürs Core-ML-Vorbereiten. Beim Beenden des Prozesses warten wir auf ihn (atexit, läuft vor
        // dem Abbau von ONNX Runtime) – sonst könnte er mitten im Übersetzen in eine abgebaute Laufzeit greifen.
        std::thread* upgradeThread = nullptr;   // nur unter runMutex bzw. beim ersten Laden gesetzt
        void joinUpgradeAtExit()
        {
            if (upgradeThread != nullptr && upgradeThread->joinable())
                upgradeThread->join();
        }

        // Der Schlaf-Wächter läuft bis Prozessende; beim Beenden wecken und warten (vor dem Abbau von ONNX Runtime).
        std::thread* sleeperThread = nullptr;
        std::function<void()>* stopSleeper = nullptr;   // weckt den Wächter zum Beenden
        void joinSleeperAtExit()
        {
            if (stopSleeper != nullptr)
                (*stopSleeper)();
            if (sleeperThread != nullptr && sleeperThread->joinable())
                sleeperThread->join();
        }
    }

    std::string OnnxStemModel::coreMlCacheDirectory()
    {
        const char* home = std::getenv ("HOME");
        return std::string (home != nullptr ? home : "") + "/Library/Caches/Crate Cat/CoreML";
    }

    bool OnnxStemModel::isAccelerated() const noexcept { return impl->accelerated.load(); }
    bool OnnxStemModel::returnsMemory() const noexcept { return impl->returnsMemory; }

    void OnnxStemModel::Impl::startUpgrade()
    {
        accelerated = false;
        if (! coreMlWanted())
        {
            upgradeDone = true;
            return;
        }
        upgradeDone = false;
        if (upgradeThread != nullptr)
        {
            if (upgradeThread->joinable())
                upgradeThread->join();   // das vorige Vorbereiten ist fertig (sonst schläft das Modell nie ein)
            delete upgradeThread;
        }
        upgradeThread = new std::thread ([this]
        {
            try
            {
                Ort::Session fast (env, modelPath.c_str(), makeOptions (true, envAllocator));
                Ort::Session old { nullptr };
                {
                    const std::lock_guard<std::mutex> runLock (runMutex);   // nie mitten in einem Abschnitt
                    old = std::move (session);
                    session = std::move (fast);
                    accelerated = true;
                }
            }
            catch (const Ort::Exception&)
            {
                // Core ML geht nicht (älteres macOS, Speicher …) -> es bleibt einfach die CPU
            }
            upgradeDone = true;
        });
    }

    void OnnxStemModel::Impl::sleeperLoop()
    {
        std::unique_lock<std::mutex> lock (sleeperMutex);
        while (! exiting)
        {
            sleeperWake.wait_for (lock, std::chrono::milliseconds (250));
            if (exiting || asleep.load() || ! upgradeDone.load())
                continue;   // schläft schon / Core ML wird gerade vorbereitet (nie mittendrin abbauen)
            std::unique_lock<std::mutex> runLock (runMutex, std::try_to_lock);
            if (! runLock.owns_lock())
                continue;   // rechnet gerade
            const auto idle = std::chrono::duration<double> (std::chrono::steady_clock::now() - lastUse).count();
            if (idle < OnnxStemModel::sleepAfterSeconds.load() || ! upgradeDone.load())
                continue;
            session = Ort::Session { nullptr };   // Modell, Core-ML-Speicher (Grafik) und Puffer frei
            accelerated = false;
            asleep = true;
            ++sleepCount;
            runLock.unlock();
            if (returnsMemory)
                ReturningAllocator::trim();
        }
    }

    bool OnnxStemModel::isAsleep() const noexcept { return impl->asleep.load(); }
    int OnnxStemModel::getSleepCount() const noexcept { return impl->sleepCount.load(); }
    int OnnxStemModel::getWakeCount() const noexcept { return impl->wakeCount.load(); }

    void OnnxStemModel::releaseScratch()
    {
        // Teilen sich mehrere Instanzen das Modell und trennt eine andere noch, füllt sie den Vorrat einfach neu.
        if (impl->returnsMemory)
            ReturningAllocator::trim();
    }

    bool OnnxStemModel::waitForAcceleration (int timeoutMs) const
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds (timeoutMs);
        while (! impl->upgradeDone.load() && std::chrono::steady_clock::now() < end)
            std::this_thread::sleep_for (std::chrono::milliseconds (50));
        return impl->accelerated.load();
    }

    OnnxStemModel::~OnnxStemModel() = default;

    std::string OnnxStemModel::userDirectory()
    {
        if (const char* overrideDir = std::getenv ("DIG_STEMS_DIR"); overrideDir != nullptr && *overrideDir != 0)
            return overrideDir;
        const char* home = std::getenv ("HOME");
        return std::string (home != nullptr ? home : "") + "/Library/Application Support/Crate Cat/stems";
    }

    std::string OnnxStemModel::defaultDirectory()
    {
        const auto own = userDirectory();
        const auto complete = [] (const std::string& d) { return fileExists (d + "/libonnxruntime.dylib") && fileExists (d + "/htdemucs.onnx"); };
        if (std::getenv ("DIG_STEMS_DIR") != nullptr || complete (own))
            return own;
        const std::string shared = "/Library/Application Support/Crate Cat/stems";   // vom Installer (pkg)
        return complete (shared) ? shared : own;
    }

    bool OnnxStemModel::isInstalled()
    {
        const auto dir = defaultDirectory();
        return fileExists (dir + "/libonnxruntime.dylib") && fileExists (dir + "/htdemucs.onnx");
    }

    std::shared_ptr<OnnxStemModel> OnnxStemModel::shared (std::string& error)
    {
        // Absichtlich nie zerstört: Beim Beenden räumt ONNX Runtime (eigene dylib) sich zuerst selbst ab –
        // ein späteres Aufräumen unserer Sitzung stürzte dann ab („mutex lock failed“). Der Prozess gibt alles ohnehin frei.
        static auto* mutex = new std::mutex();
        static auto* instancePtr = new std::shared_ptr<OnnxStemModel>();
        auto& instance = *instancePtr;
        const std::lock_guard<std::mutex> lock (*mutex);
        if (instance != nullptr)
            return instance;

        const auto dir = defaultDirectory();
        const auto dylib = dir + "/libonnxruntime.dylib";
        const auto modelPath = dir + "/htdemucs.onnx";
        if (! fileExists (dylib) || ! fileExists (modelPath))
        {
            error = "Stem engine not installed (" + dir + ")";
            return nullptr;
        }
        if (loadRuntime (dylib, error) == nullptr)
            return nullptr;

        try
        {
            std::shared_ptr<OnnxStemModel> model (new OnnxStemModel());
            model->impl = std::make_unique<Impl>();
            const bool envAllocator = registerReturningAllocator (model->impl->env);
            model->impl->returnsMemory = envAllocator;
            model->impl->session = Ort::Session (model->impl->env, modelPath.c_str(), makeOptions (false, envAllocator));
            instance = model;

            model->impl->modelPath = modelPath;
            model->impl->envAllocator = envAllocator;
            model->impl->startUpgrade();
            std::atexit (joinUpgradeAtExit);

            Impl* impl = model->impl.get();   // das Modell lebt bis Prozessende (siehe oben)
            stopSleeper = new std::function<void()> ([impl]
            {
                {
                    const std::lock_guard<std::mutex> sleeperLock (impl->sleeperMutex);
                    impl->exiting = true;
                }
                impl->sleeperWake.notify_all();
            });
            sleeperThread = new std::thread ([impl] { impl->sleeperLoop(); });
            std::atexit (joinSleeperAtExit);   // läuft vor joinUpgradeAtExit (umgekehrte Reihenfolge)
            return instance;
        }
        catch (const Ort::Exception& e)
        {
            error = std::string ("Cannot load the model: ") + e.what();
            return nullptr;
        }
    }

    bool OnnxStemModel::run (const float* mix, const float* mag, float* specOut, float* timeOut, std::string& error)
    {
        constexpr int64_t L = StemSpectrum::kSegment, F = StemSpectrum::kBins, T = StemSpectrum::kFrames;
        const int64_t mixShape[] = { 1, 2, L };
        const int64_t magShape[] = { 1, 4, F, T };
        const int64_t specShape[] = { 1, 4, 4, F, T };
        const int64_t timeShape[] = { 1, 4, 2, L };
        try
        {
            const std::lock_guard<std::mutex> lock (impl->runMutex);
            if (impl->asleep.load())
            {
                // Aufwachen: sofort auf der CPU (0,2 s), Core ML übernimmt wieder im Hintergrund (aus dem Cache ~5–7 s)
                impl->session = Ort::Session (impl->env, impl->modelPath.c_str(), makeOptions (false, impl->envAllocator));
                impl->asleep = false;
                ++impl->wakeCount;
                impl->startUpgrade();   // wartet erst auf runMutex, wenn Core ML bereit ist
            }
            struct Touch { std::chrono::steady_clock::time_point& t; ~Touch() { t = std::chrono::steady_clock::now(); } } touch { impl->lastUse };
            auto& mem = impl->memory;
            Ort::Value inputs[] = {
                Ort::Value::CreateTensor<float> (mem, const_cast<float*> (mix), (size_t) (2 * L), mixShape, 3),
                Ort::Value::CreateTensor<float> (mem, const_cast<float*> (mag), (size_t) (4 * F * T), magShape, 4) };
            Ort::Value outputs[] = {
                Ort::Value::CreateTensor<float> (mem, specOut, (size_t) (16 * F * T), specShape, 5),
                Ort::Value::CreateTensor<float> (mem, timeOut, (size_t) (8 * L), timeShape, 4) };
            const char* inNames[] = { "mix", "mag" };
            const char* outNames[] = { "spec_out", "time_out" };
            impl->session.Run (Ort::RunOptions { nullptr }, inNames, inputs, 2, outNames, outputs, 2);
            return true;
        }
        catch (const Ort::Exception& e)
        {
            error = std::string ("Stem separation failed: ") + e.what();
            return false;
        }
    }
}

#else
// Windows: noch ohne Stem-Engine. Gleiche Schnittstelle, meldet nur „nicht verfügbar“ (Mischpult bleibt aus).
#include "Paths.h"

namespace dig
{
    struct OnnxStemModel::Impl {};

    OnnxStemModel::~OnnxStemModel() = default;
    std::string OnnxStemModel::userDirectory()
    {
        return dig::paths::appData().getChildFile ("stems").getFullPathName().toStdString();
    }
    std::string OnnxStemModel::defaultDirectory() { return userDirectory(); }
    bool OnnxStemModel::isInstalled() { return false; }
    std::shared_ptr<OnnxStemModel> OnnxStemModel::shared (std::string& error)
    {
        error = "The stem engine isn't available on this system yet";
        return nullptr;
    }
    bool OnnxStemModel::run (const float*, const float*, float*, float*, std::string& error)
    {
        error = "The stem engine isn't available on this system yet";
        return false;
    }
    bool OnnxStemModel::isAccelerated() const noexcept { return false; }
    bool OnnxStemModel::waitForAcceleration (int) const { return false; }
    std::string OnnxStemModel::coreMlCacheDirectory() { return dig::paths::caches().getChildFile ("CoreML").getFullPathName().toStdString(); }
    bool OnnxStemModel::returnsMemory() const noexcept { return false; }
    void OnnxStemModel::releaseScratch() {}
    bool OnnxStemModel::isAsleep() const noexcept { return false; }
    int OnnxStemModel::getSleepCount() const noexcept { return 0; }
    int OnnxStemModel::getWakeCount() const noexcept { return 0; }
}
#endif
