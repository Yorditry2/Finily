#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>
#include <memory>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif

#if __has_include("onnxruntime_c_api.h")
#include "onnxruntime_c_api.h"
#else
#include "../../third_party/onnxruntime/onnxruntime_c_api.h"
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace finily {

template <typename T>
struct OrtHandle {
    void (ORT_API_CALL* release)(T*) = nullptr;
    T* ptr = nullptr;

    OrtHandle() = default;
    OrtHandle(void (ORT_API_CALL* rel)(T*), T* p = nullptr)
        : release(rel)
        , ptr(p) {}
    ~OrtHandle() { reset(); }

    OrtHandle(const OrtHandle&) = delete;
    OrtHandle& operator=(const OrtHandle&) = delete;

    OrtHandle(OrtHandle&& other) noexcept
        : release(other.release)
        , ptr(other.ptr) {
        other.release = nullptr;
        other.ptr = nullptr;
    }
    OrtHandle& operator=(OrtHandle&& other) noexcept {
        if (this != &other) {
            reset();
            release = other.release;
            ptr = other.ptr;
            other.release = nullptr;
            other.ptr = nullptr;
        }
        return *this;
    }

    void reset(T* p = nullptr) {
        if (ptr && release)
            release(ptr);
        ptr = p;
    }

    T* get() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

struct OrtAllocString {
    const OrtApi* api = nullptr;
    OrtAllocator* allocator = nullptr;
    char* ptr = nullptr;

    ~OrtAllocString() {
        if (ptr && api && allocator) {
            if (OrtStatus* st = api->AllocatorFree(allocator, ptr))
                api->ReleaseStatus(st);
        }
    }
};

bool ortCheck(const OrtApi* api, OrtStatus* status, QString* errorOut = nullptr);
QStringList buildOrtLibraryCandidates();

// Cargador dinámico compartido de ONNX Runtime (QLibrary) sin dependencia en tiempo de enlace.
// Mantiene vivos QLibrary, OrtEnv y OrtMemoryInfo en orden seguro de destrucción.
class OnnxRuntimeLoader {
public:
    static OnnxRuntimeLoader& instance();

    bool ensureLoaded(QString* errorOut = nullptr);
    bool isAvailable(QString* errorOut = nullptr);

    const OrtApi* api() const;
    OrtEnv* env() const;
    OrtMemoryInfo* cpuMemoryInfo() const;
    QString loadedLibraryPath() const;

private:
    OnnxRuntimeLoader();
    ~OnnxRuntimeLoader();
    OnnxRuntimeLoader(const OnnxRuntimeLoader&) = delete;
    OnnxRuntimeLoader& operator=(const OnnxRuntimeLoader&) = delete;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace finily
