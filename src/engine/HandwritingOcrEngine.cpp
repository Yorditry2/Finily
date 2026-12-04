#include "HandwritingOcrEngine.h"

#include "MathOcrEngine.h"
#include "OnnxRuntimeLoader.h"
#include "SpellChecker.h"
#include "core/Utils.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <utility>
#include <vector>

namespace finily {
namespace {

constexpr int kDefaultRecHeight = 48;
constexpr int kMinRecWidth = 64;
constexpr int kMaxRecWidth = 2400;
constexpr int kTrOcrDefaultSize = 384;
constexpr int kTrOcrLineRasterHeight = 128;
constexpr int kTrOcrMinRasterWidth = 128;
constexpr int kTrOcrMaxRasterWidth = 4096;
constexpr int kTrOcrBeamWidth = 2;
constexpr int kTrOcrMaxTokens = 64;
constexpr int kTrOcrMaxCandidates = 4;
constexpr double kTrOcrLengthPenaltyAlpha = 0.6;
constexpr int kTrOcrExtraStepsAfterFirstEos = 2;
constexpr float kTrOcrAdaptiveSplitMargin = 1.35f;
constexpr float kTrOcrLogitExpCutoff = 18.0f;
constexpr double kNegInf = -std::numeric_limits<double>::infinity();

bool fileNonEmpty(const QString& path) {
    const QFileInfo fi(path);
    return fi.exists() && fi.isFile() && fi.size() > 0;
}

bool readJsonFile(const QString& path, QJsonObject& outObj, QString* errorOut = nullptr) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("No se pudo abrir %1").arg(path);
        return false;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut)
            *errorOut = QStringLiteral("JSON inválido en %1: %2").arg(path, pe.errorString());
        return false;
    }
    outObj = doc.object();
    return true;
}

bool isRecognizableInkTool(ToolType tool) {
    return tool != ToolType::Highlighter && tool != ToolType::Laser;
}

double medianValue(QVector<double> values) {
    if (values.isEmpty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const qsizetype n = values.size();
    if (n % 2 == 1)
        return values[n / 2];
    return 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

double logSumExp(double a, double b) {
    if (a == kNegInf)
        return b;
    if (b == kNegInf)
        return a;
    if (a < b)
        std::swap(a, b);
    return a + std::log1p(std::exp(b - a));
}

bool computeExactStrokeBounds(const Stroke& stroke, QRectF& outBounds) {
    bool hasValidPoint = false;
    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();

    for (const StrokePoint& pt : stroke.points) {
        if (!isFinite(pt.x) || !isFinite(pt.y))
            continue;
        minX = std::min(minX, pt.x);
        minY = std::min(minY, pt.y);
        maxX = std::max(maxX, pt.x);
        maxY = std::max(maxY, pt.y);
        hasValidPoint = true;
    }
    if (!hasValidPoint)
        return false;

    const QRectF& stored = stroke.bounds;
    if (stored.isValid() && !stored.isNull()
        && isFinite(stored.left()) && isFinite(stored.top())
        && isFinite(stored.right()) && isFinite(stored.bottom())) {
        outBounds = stored;
    } else {
        outBounds = QRectF(minX, minY, maxX - minX, maxY - minY);
    }
    return true;
}

QStringList readDictionaryLines(const QString& dictPath, QString* errorOut) {
    QFile file(dictPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("No se pudo abrir el diccionario: %1").arg(dictPath);
        return {};
    }

    QByteArray raw = file.readAll();
    if (raw.startsWith("\xEF\xBB\xBF"))
        raw.remove(0, 3);

    QString content = QString::fromUtf8(raw);
    content.remove(u'\r');
    if (content.endsWith(u'\n'))
        content.chop(1);
    if (content.isEmpty())
        return {};

    return content.split(u'\n', Qt::KeepEmptyParts);
}

QString findDictPath(const QDir& dir) {
    const QString primary = dir.filePath(QStringLiteral("dict.txt"));
    if (fileNonEmpty(primary))
        return primary;
    const QString secondary = dir.filePath(QStringLiteral("ppocrv5_latin_dict.txt"));
    if (fileNonEmpty(secondary))
        return secondary;
    return {};
}

bool hasPaddleModelFiles(const QDir& dir) {
    return dir.exists() && fileNonEmpty(dir.filePath(QStringLiteral("rec.onnx")))
           && !findDictPath(dir).isEmpty();
}

bool hasTrOcrModelFiles(const QDir& dir) {
    return dir.exists() && fileNonEmpty(dir.filePath(QStringLiteral("encoder_model.onnx")))
           && fileNonEmpty(dir.filePath(QStringLiteral("decoder_model.onnx")))
           && fileNonEmpty(dir.filePath(QStringLiteral("tokenizer.json")));
}

bool inspectSessionNames(const OrtApi* api,
                         OrtSession* session,
                         QVector<QByteArray>& inputNames,
                         QVector<QByteArray>& outputNames,
                         QString* errorOut) {
    OrtAllocator* allocator = nullptr;
    if (!ortCheck(api, api->GetAllocatorWithDefaultOptions(&allocator), errorOut) || !allocator)
        return false;

    size_t inCount = 0;
    if (!ortCheck(api, api->SessionGetInputCount(session, &inCount), errorOut))
        return false;
    inputNames.clear();
    inputNames.reserve(qsizetype(inCount));
    for (size_t i = 0; i < inCount; ++i) {
        OrtAllocString s{api, allocator, nullptr};
        if (!ortCheck(api, api->SessionGetInputName(session, i, allocator, &s.ptr), errorOut))
            return false;
        inputNames.append(QByteArray(s.ptr));
    }

    size_t outCount = 0;
    if (!ortCheck(api, api->SessionGetOutputCount(session, &outCount), errorOut))
        return false;
    outputNames.clear();
    outputNames.reserve(qsizetype(outCount));
    for (size_t i = 0; i < outCount; ++i) {
        OrtAllocString s{api, allocator, nullptr};
        if (!ortCheck(api, api->SessionGetOutputName(session, i, allocator, &s.ptr), errorOut))
            return false;
        outputNames.append(QByteArray(s.ptr));
    }
    return true;
}

QImage prepareImageForTrOcr(const QImage& image, int targetW, int targetH) {
    QImage rgb;
    if (image.hasAlphaChannel()) {
        rgb = QImage(image.size(), QImage::Format_RGB888);
        rgb.fill(Qt::white);
        QPainter p(&rgb);
        p.drawImage(0, 0, image);
        p.end();
    } else {
        rgb = (image.format() == QImage::Format_RGB888)
                  ? image
                  : image.convertToFormat(QImage::Format_RGB888);
    }

    const int w = rgb.width();
    const int h = rgb.height();
    int minX = w;
    int minY = h;
    int maxX = -1;
    int maxY = -1;

    for (int y = 0; y < h; ++y) {
        const uint8_t* row = rgb.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            if (row[3 * x + 0] < 245 || row[3 * x + 1] < 245 || row[3 * x + 2] < 245) {
                minX = std::min(minX, x);
                minY = std::min(minY, y);
                maxX = std::max(maxX, x);
                maxY = std::max(maxY, y);
            }
        }
    }

    QImage prepared = rgb;
    if (maxX >= minX && maxY >= minY) {
        const QImage cropped = rgb.copy(minX, minY, maxX - minX + 1, maxY - minY + 1);
        constexpr int kMarginX = 16;
        constexpr int kMarginY = 14;
        QImage withMargin(cropped.width() + kMarginX * 2,
                          cropped.height() + kMarginY * 2,
                          QImage::Format_RGB888);
        withMargin.fill(Qt::white);
        {
            QPainter p(&withMargin);
            p.drawImage(kMarginX, kMarginY, cropped);
        }

        if (double(withMargin.width()) < double(withMargin.height()) * 1.4) {
            const int paddedW = std::max(withMargin.width(),
                                         int(std::ceil(double(withMargin.height()) * 1.6)));
            QImage padded(paddedW, withMargin.height(), QImage::Format_RGB888);
            padded.fill(Qt::white);
            QPainter p(&padded);
            p.drawImage((paddedW - withMargin.width()) / 2, 0, withMargin);
            p.end();
            prepared = std::move(padded);
        } else {
            prepared = std::move(withMargin);
        }
    }

    if (prepared.width() != targetW || prepared.height() != targetH) {
        prepared = prepared.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (prepared.format() != QImage::Format_RGB888)
            prepared = prepared.convertToFormat(QImage::Format_RGB888);
    }
    return prepared;
}

bool hasRepetitionLoop(const QVector<int64_t>& seq, int64_t nextTok) {
    // seq[0] es BOS/decoder_start_token_id; los tokens generados comienzan en el índice 1.
    const qsizetype n = seq.size();
    if (n >= 5
        && seq[n - 1] == nextTok
        && seq[n - 2] == nextTok
        && seq[n - 3] == nextTok
        && seq[n - 4] == nextTok) {
        return true;
    }
    if (n >= 6) {
        const int64_t a = seq[n - 1];
        const int64_t b = nextTok;
        if (seq[n - 2] == b && seq[n - 3] == a && seq[n - 4] == b && seq[n - 5] == a)
            return true;
    }
    return false;
}

struct TokenParts {
    QString prefix;
    QString core;
    QString suffix;
};

TokenParts splitLeadingTrailingPunct(const QString& token) {
    TokenParts parts;
    qsizetype start = 0;
    const qsizetype n = token.size();
    while (start < n && !token[start].isLetterOrNumber())
        ++start;

    qsizetype end = n;
    while (end > start && !token[end - 1].isLetterOrNumber())
        --end;

    parts.prefix = token.left(start);
    parts.core = token.mid(start, end - start);
    parts.suffix = token.mid(end);
    return parts;
}

QStringList extractWordCores(const QString& text) {
    QStringList out;
    const QStringList tokens = text.split(QRegularExpression(QStringLiteral("\\s+")),
                                          Qt::SkipEmptyParts);
    out.reserve(tokens.size());
    for (const QString& tok : tokens) {
        const TokenParts p = splitLeadingTrailingPunct(tok);
        if (!p.core.isEmpty())
            out.append(p.core);
    }
    return out;
}

int levenshteinDistance(const QString& a, const QString& b) {
    const qsizetype m = a.size();
    const qsizetype n = b.size();
    if (m == 0)
        return int(n);
    if (n == 0)
        return int(m);

    std::vector<int> prev(size_t(n) + 1);
    std::vector<int> curr(size_t(n) + 1);
    std::iota(prev.begin(), prev.end(), 0);

    for (qsizetype i = 0; i < m; ++i) {
        curr[0] = int(i + 1);
        for (qsizetype j = 0; j < n; ++j) {
            const int cost = (a[i] == b[j]) ? 0 : 1;
            curr[size_t(j + 1)] = std::min({
                prev[size_t(j + 1)] + 1,
                curr[size_t(j)] + 1,
                prev[size_t(j)] + cost,
            });
        }
        std::swap(prev, curr);
    }
    return prev[size_t(n)];
}

QString encodeWordKey(const QString& wordLower) {
    return QString::fromLatin1(wordLower.toUtf8().toHex());
}

QString matchWordCasing(const QString& originalCore, const QString& targetLower) {
    if (targetLower.isEmpty() || originalCore.isEmpty())
        return targetLower;

    bool hasLetter = false;
    bool allUpper = true;
    for (const QChar ch : originalCore) {
        if (ch.isLetter()) {
            hasLetter = true;
            if (!ch.isUpper()) {
                allUpper = false;
                break;
            }
        }
    }
    if (hasLetter && allUpper)
        return targetLower.toUpper();

    if (originalCore[0].isUpper())
        return targetLower[0].toUpper() + targetLower.mid(1);

    return targetLower;
}

} // namespace

struct HandwritingOcrEngine::Impl {
    mutable QMutex mutex;
    HandwritingModelBackend backend = HandwritingModelBackend::None;

    // Estado PaddleOCR CTC
    OrtHandle<OrtSession> session;
    QByteArray inputName = QByteArrayLiteral("x");
    QByteArray outputName = QByteArrayLiteral("fetch_name_0");
    int inputHeight = kDefaultRecHeight;
    int outputNumClasses = 0;
    qsizetype baseDictCount = 0;
    QStringList charset;

    // Estado TrOCR Encoder-Decoder Seq2Seq
    OrtHandle<OrtSession> encoderSession;
    OrtHandle<OrtSession> decoderSession;
    QByteArray encoderInputName = QByteArrayLiteral("pixel_values");
    QByteArray encoderOutputName = QByteArrayLiteral("last_hidden_state");
    QByteArray decoderInputIdsName = QByteArrayLiteral("input_ids");
    QByteArray decoderEncHiddenName = QByteArrayLiteral("encoder_hidden_states");
    QByteArray decoderLogitsName = QByteArrayLiteral("logits");
    MathOcrTokenizer tokenizer;
    int trOcrInputWidth = kTrOcrDefaultSize;
    int trOcrInputHeight = kTrOcrDefaultSize;
    float trOcrRescaleFactor = 1.0f / 255.0f;
    std::array<float, 3> trOcrImageMean = {0.5f, 0.5f, 0.5f};
    std::array<float, 3> trOcrImageStd = {0.5f, 0.5f, 0.5f};
    int64_t decoderStartTokenId = 2;
    int64_t eosTokenId = 2;
    int64_t padTokenId = 1;
    int trOcrMaxTokens = kTrOcrMaxTokens;

    QString loadedModelDir;
    bool modelLoaded = false;

    ~Impl() {
        resetSession();
    }

    void resetSession() {
        decoderSession.reset();
        encoderSession.reset();
        tokenizer.clear();
        encoderInputName = QByteArrayLiteral("pixel_values");
        encoderOutputName = QByteArrayLiteral("last_hidden_state");
        decoderInputIdsName = QByteArrayLiteral("input_ids");
        decoderEncHiddenName = QByteArrayLiteral("encoder_hidden_states");
        decoderLogitsName = QByteArrayLiteral("logits");
        trOcrInputWidth = kTrOcrDefaultSize;
        trOcrInputHeight = kTrOcrDefaultSize;
        trOcrRescaleFactor = 1.0f / 255.0f;
        trOcrImageMean = {0.5f, 0.5f, 0.5f};
        trOcrImageStd = {0.5f, 0.5f, 0.5f};
        decoderStartTokenId = 2;
        eosTokenId = 2;
        padTokenId = 1;
        trOcrMaxTokens = kTrOcrMaxTokens;

        session.reset();
        inputName = QByteArrayLiteral("x");
        outputName = QByteArrayLiteral("fetch_name_0");
        inputHeight = kDefaultRecHeight;
        outputNumClasses = 0;
        baseDictCount = 0;
        charset.clear();

        backend = HandwritingModelBackend::None;
        loadedModelDir.clear();
        modelLoaded = false;
    }

    bool loadPaddleModelLocked(const QDir& dir, const QString& canonical, QString* errorOut) {
        auto& loader = OnnxRuntimeLoader::instance();
        if (!loader.ensureLoaded(errorOut))
            return false;

        const OrtApi* api = loader.api();
        OrtEnv* env = loader.env();
        if (!api || !env) {
            if (errorOut)
                *errorOut = QStringLiteral("ONNX Runtime no inicializado.");
            return false;
        }

        const QString recPath = dir.filePath(QStringLiteral("rec.onnx"));
        const QString dictPath = findDictPath(dir);
        const QStringList dictLines = readDictionaryLines(dictPath, errorOut);
        if (dictLines.isEmpty()) {
            if (errorOut && errorOut->isEmpty())
                *errorOut = QStringLiteral("El diccionario está vacío: %1").arg(dictPath);
            return false;
        }

        resetSession();

        OrtSessionOptions* rawOpts = nullptr;
        if (!ortCheck(api, api->CreateSessionOptions(&rawOpts), errorOut) || !rawOpts)
            return false;
        OrtHandle<OrtSessionOptions> opts(api->ReleaseSessionOptions, rawOpts);

        const int threads = std::clamp(QThread::idealThreadCount() / 2, 1, 3);
        if (!ortCheck(api, api->SetIntraOpNumThreads(opts.get(), threads), errorOut)
            || !ortCheck(api, api->SetInterOpNumThreads(opts.get(), 1), errorOut)
            || !ortCheck(api, api->SetSessionExecutionMode(opts.get(), ORT_SEQUENTIAL), errorOut)
            || !ortCheck(api, api->SetSessionGraphOptimizationLevel(opts.get(), ORT_ENABLE_ALL), errorOut)) {
            return false;
        }

#ifdef _WIN32
        const std::wstring recNative = recPath.toStdWString();
        const ORTCHAR_T* recPtr = recNative.c_str();
#else
        const QByteArray recNative = QFile::encodeName(recPath);
        const ORTCHAR_T* recPtr = recNative.constData();
#endif

        OrtSession* rawSession = nullptr;
        if (!ortCheck(api, api->CreateSession(env, recPtr, opts.get(), &rawSession), errorOut) || !rawSession)
            return false;
        OrtHandle<OrtSession> newSession(api->ReleaseSession, rawSession);

        OrtAllocator* allocator = nullptr;
        if (!ortCheck(api, api->GetAllocatorWithDefaultOptions(&allocator), errorOut) || !allocator)
            return false;

        size_t inCount = 0;
        size_t outCount = 0;
        if (!ortCheck(api, api->SessionGetInputCount(newSession.get(), &inCount), errorOut)
            || !ortCheck(api, api->SessionGetOutputCount(newSession.get(), &outCount), errorOut)) {
            return false;
        }
        if (inCount == 0 || outCount == 0) {
            if (errorOut)
                *errorOut = QStringLiteral("El modelo ONNX no tiene entradas o salidas válidas.");
            return false;
        }

        OrtAllocString inNameAlloc{api, allocator, nullptr};
        if (!ortCheck(api, api->SessionGetInputName(newSession.get(), 0, allocator, &inNameAlloc.ptr), errorOut)
            || !inNameAlloc.ptr) {
            return false;
        }
        QByteArray resolvedInName(inNameAlloc.ptr);

        OrtAllocString outNameAlloc{api, allocator, nullptr};
        if (!ortCheck(api, api->SessionGetOutputName(newSession.get(), 0, allocator, &outNameAlloc.ptr), errorOut)
            || !outNameAlloc.ptr) {
            return false;
        }
        QByteArray resolvedOutName(outNameAlloc.ptr);

        int resolvedHeight = kDefaultRecHeight;
        OrtTypeInfo* rawInType = nullptr;
        if (ortCheck(api, api->SessionGetInputTypeInfo(newSession.get(), 0, &rawInType)) && rawInType) {
            OrtHandle<OrtTypeInfo> inType(api->ReleaseTypeInfo, rawInType);
            const OrtTensorTypeAndShapeInfo* tensorInfo = nullptr;
            if (ortCheck(api, api->CastTypeInfoToTensorInfo(inType.get(), &tensorInfo)) && tensorInfo) {
                size_t dimCount = 0;
                if (ortCheck(api, api->GetDimensionsCount(tensorInfo, &dimCount)) && dimCount == 4) {
                    std::vector<int64_t> dims(dimCount, 0);
                    if (ortCheck(api, api->GetDimensions(tensorInfo, dims.data(), dimCount))) {
                        if (dims[2] >= 16 && dims[2] <= 256)
                            resolvedHeight = int(dims[2]);
                    }
                }
            }
        }

        int resolvedNumClasses = 0;
        OrtTypeInfo* rawOutType = nullptr;
        if (ortCheck(api, api->SessionGetOutputTypeInfo(newSession.get(), 0, &rawOutType)) && rawOutType) {
            OrtHandle<OrtTypeInfo> outType(api->ReleaseTypeInfo, rawOutType);
            const OrtTensorTypeAndShapeInfo* tensorInfo = nullptr;
            if (ortCheck(api, api->CastTypeInfoToTensorInfo(outType.get(), &tensorInfo)) && tensorInfo) {
                size_t dimCount = 0;
                if (ortCheck(api, api->GetDimensionsCount(tensorInfo, &dimCount)) && dimCount >= 2) {
                    std::vector<int64_t> dims(dimCount, 0);
                    if (ortCheck(api, api->GetDimensions(tensorInfo, dims.data(), dimCount))) {
                        if (dims.back() > 0)
                            resolvedNumClasses = int(dims.back());
                    }
                }
            }
        }

        QStringList builtCharset;
        builtCharset.reserve(dictLines.size() + 2);
        builtCharset.append(QString()); // índice 0 = CTC blank
        for (const QString& line : dictLines)
            builtCharset.append(line);
        if (resolvedNumClasses > 0 && resolvedNumClasses == dictLines.size() + 2)
            builtCharset.append(QStringLiteral(" "));

        session = std::move(newSession);
        inputName = std::move(resolvedInName);
        outputName = std::move(resolvedOutName);
        inputHeight = resolvedHeight;
        outputNumClasses = resolvedNumClasses;
        baseDictCount = dictLines.size();
        charset = std::move(builtCharset);
        backend = HandwritingModelBackend::PaddleCtc;
        loadedModelDir = canonical;
        modelLoaded = true;
        return true;
    }

    bool loadTrOcrModelLocked(const QDir& dir, const QString& canonical, QString* errorOut) {
        auto& loader = OnnxRuntimeLoader::instance();
        if (!loader.ensureLoaded(errorOut))
            return false;

        const OrtApi* api = loader.api();
        OrtEnv* env = loader.env();
        if (!api || !env) {
            if (errorOut)
                *errorOut = QStringLiteral("ONNX Runtime no inicializado.");
            return false;
        }

        const QString encoderPath = dir.filePath(QStringLiteral("encoder_model.onnx"));
        const QString decoderPath = dir.filePath(QStringLiteral("decoder_model.onnx"));
        const QString tokenizerPath = dir.filePath(QStringLiteral("tokenizer.json"));
        const QString configPath = dir.filePath(QStringLiteral("config.json"));
        const QString preprocPath = dir.filePath(QStringLiteral("preprocessor_config.json"));
        const QString genConfigPath = dir.filePath(QStringLiteral("generation_config.json"));

        resetSession();

        if (!tokenizer.loadFromFile(tokenizerPath, errorOut)) {
            resetSession();
            return false;
        }

        // Valores por defecto de TrOCR (RoBERTa / VisionEncoderDecoder)
        trOcrInputWidth = kTrOcrDefaultSize;
        trOcrInputHeight = kTrOcrDefaultSize;
        trOcrRescaleFactor = 1.0f / 255.0f;
        trOcrImageMean = {0.5f, 0.5f, 0.5f};
        trOcrImageStd = {0.5f, 0.5f, 0.5f};
        decoderStartTokenId = 2;
        eosTokenId = 2;
        padTokenId = 1;
        trOcrMaxTokens = kTrOcrMaxTokens;

        QJsonObject cfgObj;
        if (QFileInfo::exists(configPath) && readJsonFile(configPath, cfgObj)) {
            if (cfgObj.contains(QStringLiteral("decoder_start_token_id"))
                && !cfgObj.value(QStringLiteral("decoder_start_token_id")).isNull()) {
                decoderStartTokenId = cfgObj.value(QStringLiteral("decoder_start_token_id")).toInteger(decoderStartTokenId);
            }
            if (cfgObj.contains(QStringLiteral("eos_token_id"))
                && !cfgObj.value(QStringLiteral("eos_token_id")).isNull()) {
                eosTokenId = cfgObj.value(QStringLiteral("eos_token_id")).toInteger(eosTokenId);
            }
            if (cfgObj.contains(QStringLiteral("pad_token_id"))
                && !cfgObj.value(QStringLiteral("pad_token_id")).isNull()) {
                padTokenId = cfgObj.value(QStringLiteral("pad_token_id")).toInteger(padTokenId);
            }

            const QJsonObject decCfg = cfgObj.value(QStringLiteral("decoder")).toObject();
            if (!decCfg.isEmpty()) {
                if (decCfg.contains(QStringLiteral("decoder_start_token_id"))
                    && !decCfg.value(QStringLiteral("decoder_start_token_id")).isNull()) {
                    decoderStartTokenId = decCfg.value(QStringLiteral("decoder_start_token_id")).toInteger(decoderStartTokenId);
                }
                if (decCfg.contains(QStringLiteral("eos_token_id"))
                    && !decCfg.value(QStringLiteral("eos_token_id")).isNull()) {
                    eosTokenId = decCfg.value(QStringLiteral("eos_token_id")).toInteger(eosTokenId);
                }
                if (decCfg.contains(QStringLiteral("pad_token_id"))
                    && !decCfg.value(QStringLiteral("pad_token_id")).isNull()) {
                    padTokenId = decCfg.value(QStringLiteral("pad_token_id")).toInteger(padTokenId);
                }
            }

            const int encSize = cfgObj.value(QStringLiteral("encoder")).toObject().value(QStringLiteral("image_size")).toInt(0);
            if (encSize >= 32 && encSize <= 2048) {
                trOcrInputWidth = encSize;
                trOcrInputHeight = encSize;
            }
        }

        QJsonObject prepRoot;
        if (QFileInfo::exists(preprocPath) && readJsonFile(preprocPath, prepRoot)) {
            const QJsonObject prepObj = prepRoot.contains(QStringLiteral("image_processor"))
                                            ? prepRoot.value(QStringLiteral("image_processor")).toObject()
                                            : prepRoot;
            const QJsonObject sizeObj = prepObj.value(QStringLiteral("size")).toObject();
            const int w = sizeObj.value(QStringLiteral("width")).toInt(0);
            const int h = sizeObj.value(QStringLiteral("height")).toInt(0);
            if (w >= 32 && w <= 2048 && h >= 32 && h <= 2048) {
                trOcrInputWidth = w;
                trOcrInputHeight = h;
            }
            const bool doRescale = prepObj.value(QStringLiteral("do_rescale")).toBool(true);
            trOcrRescaleFactor = doRescale
                                     ? float(prepObj.value(QStringLiteral("rescale_factor")).toDouble(1.0 / 255.0))
                                     : 1.0f;
            const bool doNorm = prepObj.value(QStringLiteral("do_normalize")).toBool(true);
            if (doNorm) {
                const QJsonArray meanArr = prepObj.value(QStringLiteral("image_mean")).toArray();
                const QJsonArray stdArr = prepObj.value(QStringLiteral("image_std")).toArray();
                if (meanArr.size() == 3) {
                    for (int i = 0; i < 3; ++i)
                        trOcrImageMean[size_t(i)] = float(meanArr[i].toDouble(0.5));
                }
                if (stdArr.size() == 3) {
                    for (int i = 0; i < 3; ++i) {
                        const float v = float(stdArr[i].toDouble(0.5));
                        trOcrImageStd[size_t(i)] = (std::abs(v) > 1e-6f) ? v : 1.0f;
                    }
                }
            } else {
                trOcrImageMean = {0.0f, 0.0f, 0.0f};
                trOcrImageStd = {1.0f, 1.0f, 1.0f};
            }
        }

        QJsonObject genObj;
        if (QFileInfo::exists(genConfigPath) && readJsonFile(genConfigPath, genObj)) {
            if (genObj.contains(QStringLiteral("decoder_start_token_id"))
                && !genObj.value(QStringLiteral("decoder_start_token_id")).isNull()) {
                decoderStartTokenId = genObj.value(QStringLiteral("decoder_start_token_id")).toInteger(decoderStartTokenId);
            }
            if (genObj.contains(QStringLiteral("eos_token_id"))
                && !genObj.value(QStringLiteral("eos_token_id")).isNull()) {
                eosTokenId = genObj.value(QStringLiteral("eos_token_id")).toInteger(eosTokenId);
            }
            if (genObj.contains(QStringLiteral("pad_token_id"))
                && !genObj.value(QStringLiteral("pad_token_id")).isNull()) {
                padTokenId = genObj.value(QStringLiteral("pad_token_id")).toInteger(padTokenId);
            }
        }

        OrtSessionOptions* rawOpts = nullptr;
        if (!ortCheck(api, api->CreateSessionOptions(&rawOpts), errorOut) || !rawOpts) {
            resetSession();
            return false;
        }
        OrtHandle<OrtSessionOptions> opts(api->ReleaseSessionOptions, rawOpts);

        const int threads = std::clamp(QThread::idealThreadCount() / 2, 1, 3);
        if (!ortCheck(api, api->SetIntraOpNumThreads(opts.get(), threads), errorOut)
            || !ortCheck(api, api->SetInterOpNumThreads(opts.get(), 1), errorOut)
            || !ortCheck(api, api->SetSessionExecutionMode(opts.get(), ORT_SEQUENTIAL), errorOut)
            || !ortCheck(api, api->SetSessionGraphOptimizationLevel(opts.get(), ORT_ENABLE_ALL), errorOut)) {
            resetSession();
            return false;
        }

#ifdef _WIN32
        const std::wstring encNative = encoderPath.toStdWString();
        const std::wstring decNative = decoderPath.toStdWString();
        const ORTCHAR_T* encPtr = encNative.c_str();
        const ORTCHAR_T* decPtr = decNative.c_str();
#else
        const QByteArray encNative = QFile::encodeName(encoderPath);
        const QByteArray decNative = QFile::encodeName(decoderPath);
        const ORTCHAR_T* encPtr = encNative.constData();
        const ORTCHAR_T* decPtr = decNative.constData();
#endif

        OrtSession* rawEnc = nullptr;
        if (!ortCheck(api, api->CreateSession(env, encPtr, opts.get(), &rawEnc), errorOut) || !rawEnc) {
            resetSession();
            return false;
        }
        encoderSession = OrtHandle<OrtSession>(api->ReleaseSession, rawEnc);

        OrtSession* rawDec = nullptr;
        if (!ortCheck(api, api->CreateSession(env, decPtr, opts.get(), &rawDec), errorOut) || !rawDec) {
            resetSession();
            return false;
        }
        decoderSession = OrtHandle<OrtSession>(api->ReleaseSession, rawDec);

        QVector<QByteArray> encIns, encOuts, decIns, decOuts;
        if (!inspectSessionNames(api, encoderSession.get(), encIns, encOuts, errorOut)
            || !inspectSessionNames(api, decoderSession.get(), decIns, decOuts, errorOut)) {
            resetSession();
            return false;
        }

        if (encIns.isEmpty() || encOuts.isEmpty() || decIns.size() < 2 || decOuts.isEmpty()) {
            if (errorOut)
                *errorOut = QStringLiteral("Las entradas/salidas ONNX de TrOCR no coinciden con encoder-decoder.");
            resetSession();
            return false;
        }

        encoderInputName = encIns.contains(QByteArrayLiteral("pixel_values"))
                               ? QByteArrayLiteral("pixel_values")
                               : encIns[0];
        encoderOutputName = encOuts.contains(QByteArrayLiteral("last_hidden_state"))
                                ? QByteArrayLiteral("last_hidden_state")
                                : encOuts[0];
        decoderInputIdsName = decIns.contains(QByteArrayLiteral("input_ids"))
                                  ? QByteArrayLiteral("input_ids")
                                  : decIns[0];
        decoderEncHiddenName = decIns.contains(QByteArrayLiteral("encoder_hidden_states"))
                                   ? QByteArrayLiteral("encoder_hidden_states")
                                   : decIns[1];
        decoderLogitsName = decOuts.contains(QByteArrayLiteral("logits"))
                                ? QByteArrayLiteral("logits")
                                : decOuts[0];

        backend = HandwritingModelBackend::TrOcrSeq2Seq;
        loadedModelDir = canonical;
        modelLoaded = true;
        return true;
    }

    bool loadModelLocked(const QString& requestedDir, QString* errorOut) {
        const QString dirPath = requestedDir.isEmpty()
                                    ? HandwritingOcrEngine::defaultModelDir()
                                    : requestedDir;
        const QString canonical = QFileInfo(dirPath).absoluteFilePath();
        if (modelLoaded && loadedModelDir == canonical)
            return true;

        const QDir dir(canonical);
        if (hasPaddleModelFiles(dir))
            return loadPaddleModelLocked(dir, canonical, errorOut);
        if (hasTrOcrModelFiles(dir))
            return loadTrOcrModelLocked(dir, canonical, errorOut);

        if (errorOut) {
            *errorOut = QStringLiteral(
                "No se encontró un modelo válido de escritura manuscrita "
                "(rec.onnx + dict.txt o encoder_model.onnx + decoder_model.onnx + tokenizer.json) en %1.")
                            .arg(canonical);
        }
        return false;
    }

    HandwritingOcrResult recognizePaddleLineLocked(const QImage& image,
                                                   QElapsedTimer& timer,
                                                   const OrtApi* api,
                                                   OrtMemoryInfo* memInfo) {
        QString err;
        const int targetH = inputHeight;

        QImage rgb;
        if (image.hasAlphaChannel()) {
            rgb = QImage(image.size(), QImage::Format_RGB888);
            rgb.fill(Qt::white);
            QPainter p(&rgb);
            p.drawImage(0, 0, image);
            p.end();
        } else {
            rgb = (image.format() == QImage::Format_RGB888)
                      ? image
                      : image.convertToFormat(QImage::Format_RGB888);
        }

        if (rgb.height() != targetH) {
            const int scaledW = std::max(1, int(std::lround(
                double(rgb.width()) * double(targetH) / double(std::max(1, rgb.height())))));
            if (scaledW <= kMaxRecWidth) {
                rgb = rgb.scaled(scaledW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            } else {
                const int scaledH = std::clamp(
                    int(std::lround(double(rgb.height()) * double(kMaxRecWidth) / double(std::max(1, rgb.width())))),
                    1,
                    targetH);
                QImage shrunk = rgb.scaled(kMaxRecWidth, scaledH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                QImage padded(kMaxRecWidth, targetH, QImage::Format_RGB888);
                padded.fill(Qt::white);
                QPainter p(&padded);
                p.drawImage(0, (targetH - scaledH) / 2, shrunk);
                p.end();
                rgb = std::move(padded);
            }
        }

        if (rgb.width() < kMinRecWidth) {
            QImage padded(kMinRecWidth, targetH, QImage::Format_RGB888);
            padded.fill(Qt::white);
            QPainter p(&padded);
            p.drawImage((kMinRecWidth - rgb.width()) / 2, 0, rgb);
            p.end();
            rgb = std::move(padded);
        } else if (rgb.width() > kMaxRecWidth) {
            rgb = rgb.scaled(kMaxRecWidth, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }

        if (rgb.format() != QImage::Format_RGB888)
            rgb = rgb.convertToFormat(QImage::Format_RGB888);

        const int targetW = rgb.width();
        const size_t planeSize = size_t(targetW) * size_t(targetH);
        std::vector<float> inputData(3 * planeSize);
        float* chB = inputData.data();
        float* chG = inputData.data() + planeSize;
        float* chR = inputData.data() + 2 * planeSize;

        constexpr float kInv255 = 1.0f / 255.0f;
        for (int y = 0; y < targetH; ++y) {
            const uint8_t* row = rgb.constScanLine(y);
            const size_t rowOffset = size_t(y) * size_t(targetW);
            for (int x = 0; x < targetW; ++x) {
                const size_t idx = rowOffset + size_t(x);
                const float r = (float(row[3 * x + 0]) * kInv255 - 0.5f) / 0.5f;
                const float g = (float(row[3 * x + 1]) * kInv255 - 0.5f) / 0.5f;
                const float b = (float(row[3 * x + 2]) * kInv255 - 0.5f) / 0.5f;
                chB[idx] = b;
                chG[idx] = g;
                chR[idx] = r;
            }
        }

        const std::array<int64_t, 4> inShape = {1, 3, int64_t(targetH), int64_t(targetW)};
        OrtValue* rawInTensor = nullptr;
        if (!ortCheck(api,
                      api->CreateTensorWithDataAsOrtValue(memInfo,
                                                           inputData.data(),
                                                           inputData.size() * sizeof(float),
                                                           inShape.data(),
                                                           inShape.size(),
                                                           ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                                                           &rawInTensor),
                      &err)
            || !rawInTensor) {
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        }
        OrtHandle<OrtValue> inTensor(api->ReleaseValue, rawInTensor);

        const char* inNames[] = {inputName.constData()};
        const char* outNames[] = {outputName.constData()};
        const OrtValue* inValues[] = {inTensor.get()};
        OrtValue* rawOutTensor = nullptr;

        if (!ortCheck(api,
                      api->Run(session.get(), nullptr, inNames, inValues, 1, outNames, 1, &rawOutTensor),
                      &err)
            || !rawOutTensor) {
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        }
        OrtHandle<OrtValue> outTensor(api->ReleaseValue, rawOutTensor);

        OrtTensorTypeAndShapeInfo* rawShapeInfo = nullptr;
        if (!ortCheck(api, api->GetTensorTypeAndShape(outTensor.get(), &rawShapeInfo), &err)
            || !rawShapeInfo) {
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        }
        OrtHandle<OrtTensorTypeAndShapeInfo> shapeInfo(api->ReleaseTensorTypeAndShapeInfo, rawShapeInfo);

        size_t dimCount = 0;
        if (!ortCheck(api, api->GetDimensionsCount(shapeInfo.get(), &dimCount), &err) || dimCount < 2) {
            return {false, {}, {}, {}, 0.0, 0.0,
                    QStringLiteral("Forma de salida inválida del modelo OCR."), int(timer.elapsed())};
        }
        std::vector<int64_t> outDims(dimCount, 0);
        if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), outDims.data(), dimCount), &err))
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};

        const int seqLen = int(outDims[dimCount - 2]);
        const int numClasses = int(outDims[dimCount - 1]);
        if (seqLen <= 0 || numClasses <= 1) {
            return {false, {}, {}, {}, 0.0, 0.0,
                    QStringLiteral("Dimensiones vacías en salida CTC."), int(timer.elapsed())};
        }

        void* rawOutData = nullptr;
        if (!ortCheck(api, api->GetTensorMutableData(outTensor.get(), &rawOutData), &err) || !rawOutData)
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        const float* logitsPtr = static_cast<const float*>(rawOutData);

        double firstRowSum = 0.0;
        bool allNonNeg = true;
        for (int c = 0; c < numClasses; ++c) {
            const float v = logitsPtr[c];
            if (!std::isfinite(v) || v < -1e-5f) {
                allNonNeg = false;
                break;
            }
            firstRowSum += double(v);
        }
        const bool alreadySoftmaxed = allNonNeg && firstRowSum >= 0.95 && firstRowSum <= 1.05;

        QStringList effCharset = charset;
        if (numClasses == int(baseDictCount) + 2 && effCharset.size() == baseDictCount + 1)
            effCharset.append(QStringLiteral(" "));

        const QVector<CtcDecodeCandidate> decoded =
            HandwritingOcrEngine::decodeCtcSequence(logitsPtr,
                                                    seqLen,
                                                    numClasses,
                                                    effCharset,
                                                    alreadySoftmaxed,
                                                    5,
                                                    4);

        if (decoded.isEmpty() || decoded.front().text.isEmpty()) {
            return {false, {}, {}, {}, 0.0, double(image.height()),
                    QStringLiteral("No se reconoció texto en la imagen."), int(timer.elapsed())};
        }

        HandwritingOcrResult result;
        result.ok = true;
        result.text = decoded.front().text;
        result.averageConfidence = decoded.front().confidence;
        result.estimatedLineHeight = double(image.height());
        for (const CtcDecodeCandidate& cand : decoded) {
            if (!cand.text.isEmpty() && !result.candidates.contains(cand.text))
                result.candidates.append(cand.text);
            if (result.candidates.size() >= 4)
                break;
        }

        HandwritingLineResult lineRes;
        lineRes.text = result.text;
        lineRes.candidates = result.candidates;
        lineRes.confidence = result.averageConfidence;
        lineRes.worldBounds = QRectF(0.0, 0.0, double(image.width()), double(image.height()));
        lineRes.estimatedLineHeight = double(image.height());
        result.lines.append(std::move(lineRes));
        result.elapsedMs = int(timer.elapsed());
        return result;
    }

    HandwritingOcrResult recognizeTrOcrLineLocked(const QImage& image,
                                                  QElapsedTimer& timer,
                                                  const OrtApi* api,
                                                  OrtMemoryInfo* memInfo) {
        QString err;
        const int targetW = trOcrInputWidth;
        const int targetH = trOcrInputHeight;

        const QImage rgb = prepareImageForTrOcr(image, targetW, targetH);

        // RGB888 HWC -> tensor NCHW float32 [1, 3, H, W]
        const size_t planeSize = size_t(targetW) * size_t(targetH);
        std::vector<float> inputData(3 * planeSize);
        float* chR = inputData.data();
        float* chG = inputData.data() + planeSize;
        float* chB = inputData.data() + 2 * planeSize;

        const float scale = trOcrRescaleFactor;
        const float invStdR = 1.0f / trOcrImageStd[0];
        const float invStdG = 1.0f / trOcrImageStd[1];
        const float invStdB = 1.0f / trOcrImageStd[2];
        const float meanR = trOcrImageMean[0];
        const float meanG = trOcrImageMean[1];
        const float meanB = trOcrImageMean[2];

        for (int y = 0; y < targetH; ++y) {
            const uint8_t* row = rgb.constScanLine(y);
            const size_t rowOffset = size_t(y) * size_t(targetW);
            for (int x = 0; x < targetW; ++x) {
                const size_t idx = rowOffset + size_t(x);
                chR[idx] = (float(row[3 * x + 0]) * scale - meanR) * invStdR;
                chG[idx] = (float(row[3 * x + 1]) * scale - meanG) * invStdG;
                chB[idx] = (float(row[3 * x + 2]) * scale - meanB) * invStdB;
            }
        }

        const std::array<int64_t, 4> encShape = {1, 3, int64_t(targetH), int64_t(targetW)};
        OrtValue* rawPixelTensor = nullptr;
        if (!ortCheck(api,
                      api->CreateTensorWithDataAsOrtValue(memInfo,
                                                           inputData.data(),
                                                           inputData.size() * sizeof(float),
                                                           encShape.data(),
                                                           encShape.size(),
                                                           ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                                                           &rawPixelTensor),
                      &err)
            || !rawPixelTensor) {
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        }
        OrtHandle<OrtValue> pixelTensor(api->ReleaseValue, rawPixelTensor);

        const char* encInputNames[] = {encoderInputName.constData()};
        const char* encOutputNames[] = {encoderOutputName.constData()};
        const OrtValue* encInputs[] = {pixelTensor.get()};
        OrtValue* rawEncHidden = nullptr;

        if (!ortCheck(api,
                      api->Run(encoderSession.get(),
                               nullptr,
                               encInputNames,
                               encInputs,
                               1,
                               encOutputNames,
                               1,
                               &rawEncHidden),
                      &err)
            || !rawEncHidden) {
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        }
        OrtHandle<OrtValue> encoderHidden(api->ReleaseValue, rawEncHidden);

        OrtTensorTypeAndShapeInfo* rawEncInfo = nullptr;
        if (!ortCheck(api, api->GetTensorTypeAndShape(encoderHidden.get(), &rawEncInfo), &err)
            || !rawEncInfo) {
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        }
        OrtHandle<OrtTensorTypeAndShapeInfo> encInfo(api->ReleaseTensorTypeAndShapeInfo, rawEncInfo);

        size_t encDimCount = 0;
        if (!ortCheck(api, api->GetDimensionsCount(encInfo.get(), &encDimCount), &err) || encDimCount < 2) {
            return {false, {}, {}, {}, 0.0, 0.0,
                    QStringLiteral("Forma inválida de salida del encoder TrOCR."), int(timer.elapsed())};
        }
        std::vector<int64_t> encDims(encDimCount, 0);
        if (!ortCheck(api, api->GetDimensions(encInfo.get(), encDims.data(), encDimCount), &err))
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};

        size_t encSingleElems = 1;
        for (size_t d = 1; d < encDimCount; ++d) {
            if (encDims[d] <= 0) {
                return {false, {}, {}, {}, 0.0, 0.0,
                        QStringLiteral("Dimensiones vacías en encoder_hidden_states de TrOCR."),
                        int(timer.elapsed())};
            }
            encSingleElems *= size_t(encDims[d]);
        }

        void* rawEncData = nullptr;
        if (!ortCheck(api, api->GetTensorMutableData(encoderHidden.get(), &rawEncData), &err) || !rawEncData)
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};
        const float* encHiddenSinglePtr = static_cast<const float*>(rawEncData);

        std::vector<float> encHiddenBatchBuf(size_t(kTrOcrBeamWidth) * encSingleElems);
        for (int b = 0; b < kTrOcrBeamWidth; ++b) {
            std::copy_n(encHiddenSinglePtr,
                        encSingleElems,
                        encHiddenBatchBuf.data() + size_t(b) * encSingleElems);
        }

        const char* decInputNames[] = {
            decoderInputIdsName.constData(),
            decoderEncHiddenName.constData(),
        };
        const char* decOutputNames[] = {decoderLogitsName.constData()};
        bool decoderSupportsBatch = true;

        auto runDecoderStep = [&](const QVector<QVector<int64_t>>& seqs,
                                  std::vector<float>& outLastLogits,
                                  int64_t& outVocabSize,
                                  QString* stepErr) -> bool {
            const int batchSize = int(seqs.size());
            const int64_t seqLen = int64_t(seqs[0].size());

            auto runSingle = [&](const QVector<int64_t>& seq,
                                 std::vector<float>& dstBuf,
                                 size_t dstOffset,
                                 int64_t& vocabOut,
                                 QString* singleErr) -> bool {
                const std::array<int64_t, 2> idsShape = {1, int64_t(seq.size())};
                OrtValue* rawIdsTensor = nullptr;
                if (!ortCheck(api,
                              api->CreateTensorWithDataAsOrtValue(memInfo,
                                                                   const_cast<int64_t*>(seq.data()),
                                                                   size_t(seq.size()) * sizeof(int64_t),
                                                                   idsShape.data(),
                                                                   idsShape.size(),
                                                                   ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64,
                                                                   &rawIdsTensor),
                              singleErr)
                    || !rawIdsTensor) {
                    return false;
                }
                OrtHandle<OrtValue> idsTensor(api->ReleaseValue, rawIdsTensor);

                const OrtValue* decInputs[] = {idsTensor.get(), encoderHidden.get()};
                OrtValue* rawLogits = nullptr;
                if (!ortCheck(api,
                              api->Run(decoderSession.get(),
                                       nullptr,
                                       decInputNames,
                                       decInputs,
                                       2,
                                       decOutputNames,
                                       1,
                                       &rawLogits),
                              singleErr)
                    || !rawLogits) {
                    return false;
                }
                OrtHandle<OrtValue> logitsTensor(api->ReleaseValue, rawLogits);

                OrtTensorTypeAndShapeInfo* rawShapeInfo = nullptr;
                if (!ortCheck(api, api->GetTensorTypeAndShape(logitsTensor.get(), &rawShapeInfo), singleErr)
                    || !rawShapeInfo) {
                    return false;
                }
                OrtHandle<OrtTensorTypeAndShapeInfo> shapeInfo(api->ReleaseTensorTypeAndShapeInfo, rawShapeInfo);

                size_t dimCount = 0;
                if (!ortCheck(api, api->GetDimensionsCount(shapeInfo.get(), &dimCount), singleErr) || dimCount < 2) {
                    if (singleErr)
                        *singleErr = QStringLiteral("Forma de logits inválida del decoder TrOCR.");
                    return false;
                }
                std::vector<int64_t> dims(dimCount, 0);
                if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), dims.data(), dimCount), singleErr))
                    return false;

                const int64_t outSeqLen = dims[dimCount - 2];
                const int64_t vocabSize = dims[dimCount - 1];
                if (outSeqLen <= 0 || vocabSize <= 0) {
                    if (singleErr)
                        *singleErr = QStringLiteral("Dimensiones vacías en logits del decoder TrOCR.");
                    return false;
                }

                void* rawData = nullptr;
                if (!ortCheck(api, api->GetTensorMutableData(logitsTensor.get(), &rawData), singleErr) || !rawData)
                    return false;

                vocabOut = vocabSize;
                if (dstBuf.size() < dstOffset + size_t(vocabSize))
                    dstBuf.resize(dstOffset + size_t(vocabSize));
                const float* logitsPtr = static_cast<const float*>(rawData);
                const float* lastStepPtr = logitsPtr + size_t(outSeqLen - 1) * size_t(vocabSize);
                std::copy_n(lastStepPtr, size_t(vocabSize), dstBuf.data() + dstOffset);
                return true;
            };

            if (batchSize == 1 || !decoderSupportsBatch) {
                outLastLogits.clear();
                outVocabSize = 0;
                for (int b = 0; b < batchSize; ++b) {
                    int64_t v = 0;
                    const size_t offset = (outVocabSize > 0) ? (size_t(b) * size_t(outVocabSize)) : 0;
                    if (!runSingle(seqs[b], outLastLogits, offset, v, stepErr))
                        return false;
                    if (b == 0) {
                        outVocabSize = v;
                        outLastLogits.resize(size_t(batchSize) * size_t(outVocabSize));
                    }
                }
                return true;
            }

            std::vector<int64_t> idsFlat(size_t(batchSize) * size_t(seqLen));
            for (int b = 0; b < batchSize; ++b)
                std::copy_n(seqs[b].data(), size_t(seqLen), idsFlat.data() + size_t(b) * size_t(seqLen));

            const std::array<int64_t, 2> idsShape = {int64_t(batchSize), seqLen};
            OrtValue* rawIdsTensor = nullptr;
            if (!ortCheck(api,
                          api->CreateTensorWithDataAsOrtValue(memInfo,
                                                               idsFlat.data(),
                                                               idsFlat.size() * sizeof(int64_t),
                                                               idsShape.data(),
                                                               idsShape.size(),
                                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64,
                                                               &rawIdsTensor),
                          stepErr)
                || !rawIdsTensor) {
                return false;
            }
            OrtHandle<OrtValue> idsTensor(api->ReleaseValue, rawIdsTensor);

            std::vector<int64_t> encBatchShape = encDims;
            encBatchShape[0] = int64_t(batchSize);
            OrtValue* rawEncBatchTensor = nullptr;
            if (!ortCheck(api,
                          api->CreateTensorWithDataAsOrtValue(memInfo,
                                                               encHiddenBatchBuf.data(),
                                                               size_t(batchSize) * encSingleElems * sizeof(float),
                                                               encBatchShape.data(),
                                                               encBatchShape.size(),
                                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                                                               &rawEncBatchTensor),
                          stepErr)
                || !rawEncBatchTensor) {
                return false;
            }
            OrtHandle<OrtValue> encBatchTensor(api->ReleaseValue, rawEncBatchTensor);

            const OrtValue* decInputs[] = {idsTensor.get(), encBatchTensor.get()};
            OrtValue* rawLogits = nullptr;
            QString batchErr;
            if (!ortCheck(api,
                          api->Run(decoderSession.get(),
                                   nullptr,
                                   decInputNames,
                                   decInputs,
                                   2,
                                   decOutputNames,
                                   1,
                                   &rawLogits),
                          &batchErr)
                || !rawLogits) {
                decoderSupportsBatch = false;
                outLastLogits.clear();
                outVocabSize = 0;
                for (int b = 0; b < batchSize; ++b) {
                    int64_t v = 0;
                    const size_t offset = (outVocabSize > 0) ? (size_t(b) * size_t(outVocabSize)) : 0;
                    if (!runSingle(seqs[b], outLastLogits, offset, v, stepErr))
                        return false;
                    if (b == 0) {
                        outVocabSize = v;
                        outLastLogits.resize(size_t(batchSize) * size_t(outVocabSize));
                    }
                }
                return true;
            }
            OrtHandle<OrtValue> logitsTensor(api->ReleaseValue, rawLogits);

            OrtTensorTypeAndShapeInfo* rawShapeInfo = nullptr;
            if (!ortCheck(api, api->GetTensorTypeAndShape(logitsTensor.get(), &rawShapeInfo), stepErr)
                || !rawShapeInfo) {
                return false;
            }
            OrtHandle<OrtTensorTypeAndShapeInfo> shapeInfo(api->ReleaseTensorTypeAndShapeInfo, rawShapeInfo);

            size_t dimCount = 0;
            if (!ortCheck(api, api->GetDimensionsCount(shapeInfo.get(), &dimCount), stepErr) || dimCount < 3) {
                if (stepErr)
                    *stepErr = QStringLiteral("Forma de logits batched inválida del decoder TrOCR.");
                return false;
            }
            std::vector<int64_t> dims(dimCount, 0);
            if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), dims.data(), dimCount), stepErr))
                return false;

            const int64_t outBatch = dims[0];
            const int64_t outSeqLen = dims[dimCount - 2];
            const int64_t vocabSize = dims[dimCount - 1];
            if (outBatch != batchSize || outSeqLen <= 0 || vocabSize <= 0) {
                if (stepErr)
                    *stepErr = QStringLiteral("Dimensiones inconsistentes en logits batched del decoder TrOCR.");
                return false;
            }

            void* rawData = nullptr;
            if (!ortCheck(api, api->GetTensorMutableData(logitsTensor.get(), &rawData), stepErr) || !rawData)
                return false;

            outVocabSize = vocabSize;
            outLastLogits.resize(size_t(batchSize) * size_t(vocabSize));
            const float* logitsPtr = static_cast<const float*>(rawData);
            const size_t batchStride = size_t(outSeqLen) * size_t(vocabSize);
            const size_t lastOffset = size_t(outSeqLen - 1) * size_t(vocabSize);
            for (int b = 0; b < batchSize; ++b) {
                const float* src = logitsPtr + size_t(b) * batchStride + lastOffset;
                std::copy_n(src, size_t(vocabSize), outLastLogits.data() + size_t(b) * size_t(vocabSize));
            }
            return true;
        };

        struct BeamState {
            QVector<int64_t> tokens;
            double logProbSum = 0.0;
        };

        auto normalizedScore = [](const BeamState& b) -> double {
            const int genLen = std::max(1, int(b.tokens.size()) - 1);
            return b.logProbSum / std::pow((5.0 + double(genLen)) / 6.0, kTrOcrLengthPenaltyAlpha);
        };

        QVector<BeamState> activeBeams;
        activeBeams.append(BeamState{{decoderStartTokenId}, 0.0});
        QVector<BeamState> finishedBeams;

        std::vector<float> stepLogits;
        int firstEosStep = -1;

        for (int step = 0; step < trOcrMaxTokens; ++step) {
            if (activeBeams.isEmpty())
                break;
            if (firstEosStep >= 0 && step >= firstEosStep + kTrOcrExtraStepsAfterFirstEos)
                break;

            QVector<QVector<int64_t>> batchSeqs;
            batchSeqs.reserve(activeBeams.size());
            for (const BeamState& b : activeBeams)
                batchSeqs.append(b.tokens);

            int64_t vocabSize = 0;
            if (!runDecoderStep(batchSeqs, stepLogits, vocabSize, &err))
                return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};

            const int topKPerBeam = int(std::min<int64_t>(vocabSize, kTrOcrBeamWidth * 2));
            QVector<BeamState> expanded;
            expanded.reserve(activeBeams.size() * topKPerBeam);
            bool stepIsAmbiguous = (activeBeams.size() > 1);

            for (int b = 0; b < activeBeams.size(); ++b) {
                const float* logits = stepLogits.data() + size_t(b) * size_t(vocabSize);

                float maxLogit = -std::numeric_limits<float>::infinity();
                for (int64_t v = 0; v < vocabSize; ++v) {
                    const float val = logits[v];
                    if (std::isfinite(val) && val > maxLogit)
                        maxLogit = val;
                }
                if (!std::isfinite(maxLogit))
                    continue;

                const float cutoff = maxLogit - kTrOcrLogitExpCutoff;
                double sumExp = 0.0;
                struct TokScore {
                    int64_t id = 0;
                    float logit = -std::numeric_limits<float>::infinity();
                };
                QVector<TokScore> topToks;
                topToks.reserve(topKPerBeam + 1);
                for (int64_t v = 0; v < vocabSize; ++v) {
                    const float val = logits[v];
                    if (!std::isfinite(val))
                        continue;
                    if (val >= cutoff)
                        sumExp += std::exp(double(val - maxLogit));
                    if (topToks.size() < topKPerBeam || val > topToks.back().logit) {
                        auto it = topToks.begin();
                        while (it != topToks.end() && it->logit >= val)
                            ++it;
                        topToks.insert(it, TokScore{v, val});
                        if (topToks.size() > topKPerBeam)
                            topToks.removeLast();
                    }
                }
                const double logZ = double(maxLogit) + std::log(std::max(sumExp, 1e-30));

                if (!stepIsAmbiguous && topToks.size() >= 2
                    && (topToks[0].logit - topToks[1].logit) < kTrOcrAdaptiveSplitMargin) {
                    stepIsAmbiguous = true;
                }

                const int emitCount = stepIsAmbiguous ? int(topToks.size()) : 1;
                int emitted = 0;
                for (const TokScore& ts : topToks) {
                    if (step == 0 && (ts.id == eosTokenId || ts.id == padTokenId))
                        continue;
                    if (ts.id != eosTokenId && ts.id != padTokenId
                        && hasRepetitionLoop(activeBeams[b].tokens, ts.id)) {
                        continue;
                    }
                    BeamState next;
                    next.tokens = activeBeams[b].tokens;
                    next.tokens.append(ts.id);
                    next.logProbSum = activeBeams[b].logProbSum + (double(ts.logit) - logZ);
                    expanded.append(std::move(next));
                    if (++emitted >= emitCount)
                        break;
                }
            }

            if (expanded.isEmpty())
                break;

            std::sort(expanded.begin(), expanded.end(),
                      [&](const BeamState& a, const BeamState& b) {
                          return normalizedScore(a) > normalizedScore(b);
                      });

            const int targetActiveCap = stepIsAmbiguous ? kTrOcrBeamWidth : 1;
            QVector<BeamState> nextActive;
            nextActive.reserve(targetActiveCap);
            const int considerLimit = std::min(int(expanded.size()), kTrOcrBeamWidth * 2);
            for (int i = 0; i < considerLimit; ++i) {
                const BeamState& cand = expanded[i];
                const int64_t lastTok = cand.tokens.back();
                if (lastTok == eosTokenId || lastTok == padTokenId) {
                    if (i < kTrOcrBeamWidth || finishedBeams.size() < kTrOcrBeamWidth) {
                        finishedBeams.append(cand);
                        if (firstEosStep < 0)
                            firstEosStep = step;
                    }
                } else if (nextActive.size() < targetActiveCap) {
                    nextActive.append(cand);
                }
            }

            activeBeams = std::move(nextActive);

            if (!finishedBeams.isEmpty()) {
                std::sort(finishedBeams.begin(), finishedBeams.end(),
                          [&](const BeamState& a, const BeamState& b) {
                              return normalizedScore(a) > normalizedScore(b);
                          });
                if (activeBeams.isEmpty())
                    break;
                if (finishedBeams.size() >= kTrOcrBeamWidth) {
                    const double worstFinishedRaw = finishedBeams[kTrOcrBeamWidth - 1].logProbSum;
                    if (activeBeams.front().logProbSum < worstFinishedRaw - 1.0)
                        break;
                } else if (activeBeams.front().logProbSum < finishedBeams.front().logProbSum - 1.35) {
                    break;
                }
            }
        }

        if (finishedBeams.isEmpty())
            finishedBeams = activeBeams;

        std::sort(finishedBeams.begin(), finishedBeams.end(),
                  [&](const BeamState& a, const BeamState& b) {
                      return normalizedScore(a) > normalizedScore(b);
                  });

        HandwritingOcrResult result;
        QSet<QString> seenTexts;
        double bestValidScore = kNegInf;
        double topConfidence = 0.0;

        for (const BeamState& beam : finishedBeams) {
            const QString cleaned =
                HandwritingOcrEngine::cleanRecognizedText(tokenizer.decode(beam.tokens, true));
            if (cleaned.isEmpty() || seenTexts.contains(cleaned))
                continue;

            const double score = normalizedScore(beam);
            if (bestValidScore == kNegInf) {
                bestValidScore = score;
                const int genLen = std::max(1, int(beam.tokens.size()) - 1);
                topConfidence = std::clamp(std::exp(beam.logProbSum / double(genLen)), 0.0, 1.0);
            } else if (score < bestValidScore - 2.6) {
                break;
            }

            seenTexts.insert(cleaned);
            result.candidates.append(cleaned);
            if (result.candidates.size() >= kTrOcrMaxCandidates)
                break;
        }

        if (result.candidates.isEmpty()) {
            return {false, {}, {}, {}, 0.0, double(image.height()),
                    QStringLiteral("No se reconoció texto en la imagen."), int(timer.elapsed())};
        }

        result.ok = true;
        result.text = result.candidates.front();
        result.averageConfidence = topConfidence;
        result.estimatedLineHeight = double(image.height());

        HandwritingLineResult lineRes;
        lineRes.text = result.text;
        lineRes.candidates = result.candidates;
        lineRes.confidence = result.averageConfidence;
        lineRes.worldBounds = QRectF(0.0, 0.0, double(image.width()), double(image.height()));
        lineRes.estimatedLineHeight = double(image.height());
        result.lines.append(std::move(lineRes));
        result.elapsedMs = int(timer.elapsed());
        return result;
    }

    HandwritingOcrResult recognizeLineImageLocked(const QImage& image) {
        QElapsedTimer timer;
        timer.start();

        if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
            return {false, {}, {}, {}, 0.0, 0.0,
                    QStringLiteral("Imagen vacía o inválida para OCR."), int(timer.elapsed())};
        }

        QString err;
        if (!modelLoaded && !loadModelLocked({}, &err))
            return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};

        auto& loader = OnnxRuntimeLoader::instance();
        const OrtApi* api = loader.api();
        OrtMemoryInfo* memInfo = loader.cpuMemoryInfo();
        if (!api || !memInfo) {
            return {false, {}, {}, {}, 0.0, 0.0,
                    QStringLiteral("ONNX Runtime no disponible."), int(timer.elapsed())};
        }

        if (backend == HandwritingModelBackend::TrOcrSeq2Seq)
            return recognizeTrOcrLineLocked(image, timer, api, memInfo);
        if (backend == HandwritingModelBackend::PaddleCtc)
            return recognizePaddleLineLocked(image, timer, api, memInfo);

        return {false, {}, {}, {}, 0.0, 0.0,
                QStringLiteral("Ningún backend OCR cargado."), int(timer.elapsed())};
    }
};

HandwritingOcrEngine& HandwritingOcrEngine::instance() {
    static HandwritingOcrEngine engine;
    return engine;
}

HandwritingOcrEngine::HandwritingOcrEngine()
    : m_impl(std::make_unique<Impl>()) {
    // Garantiza que OnnxRuntimeLoader se construya antes y se destruya después que este singleton.
    (void)OnnxRuntimeLoader::instance();
}

HandwritingOcrEngine::~HandwritingOcrEngine() = default;

QString HandwritingOcrEngine::defaultModelDir() {
    const QString envOverride = qEnvironmentVariable("FINILY_HANDWRITING_MODEL_DIR").trimmed();
    if (!envOverride.isEmpty())
        return envOverride;

    QString genericData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (genericData.isEmpty())
        genericData = QDir::homePath() + QStringLiteral("/.local/share");

    QStringList modelRoots;
    modelRoots.append(genericData + QStringLiteral("/Finily/models"));
    if (!QStandardPaths::isTestModeEnabled()) {
        const QString homeModels = QDir::homePath() + QStringLiteral("/.local/share/Finily/models");
        if (!modelRoots.contains(homeModels))
            modelRoots.append(homeModels);
    }

    for (const QString& root : modelRoots) {
        const QString spanishTrOcr = root + QStringLiteral("/trocr-spanish-handwritten");
        if (hasTrOcrModelFiles(QDir(spanishTrOcr)))
            return spanishTrOcr;
    }
    for (const QString& root : modelRoots) {
        const QString smallTrOcr = root + QStringLiteral("/trocr-small-handwritten");
        if (hasTrOcrModelFiles(QDir(smallTrOcr)))
            return smallTrOcr;
    }
    for (const QString& root : modelRoots) {
        const QString paddleDir = root + QStringLiteral("/latin-ppocrv5");
        if (hasPaddleModelFiles(QDir(paddleDir)))
            return paddleDir;
    }

    return modelRoots.first() + QStringLiteral("/latin-ppocrv5");
}

bool HandwritingOcrEngine::isRuntimeAvailable(QString* errorOut) const {
    return OnnxRuntimeLoader::instance().isAvailable(errorOut);
}

HandwritingModelBackend HandwritingOcrEngine::detectedBackend(const QString& modelDir) const {
    const QString dirPath = modelDir.isEmpty() ? defaultModelDir() : modelDir;
    const QDir dir(dirPath);
    if (!dir.exists())
        return HandwritingModelBackend::None;

    if (hasPaddleModelFiles(dir))
        return HandwritingModelBackend::PaddleCtc;

    if (hasTrOcrModelFiles(dir))
        return HandwritingModelBackend::TrOcrSeq2Seq;

    return HandwritingModelBackend::None;
}

bool HandwritingOcrEngine::isModelReady(const QString& modelDir) const {
    return detectedBackend(modelDir) != HandwritingModelBackend::None;
}

bool HandwritingOcrEngine::loadModel(const QString& modelDir, QString* errorOut) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->loadModelLocked(modelDir, errorOut);
}

void HandwritingOcrEngine::unloadModel() {
    QMutexLocker locker(&m_impl->mutex);
    m_impl->resetSession();
}

QVector<HandwritingLineGroup> HandwritingOcrEngine::segmentStrokesIntoLines(
    const QVector<Stroke>& strokes,
    const QSet<QString>& selectedIds) {
    if (strokes.isEmpty() || selectedIds.isEmpty())
        return {};

    struct StrokeInfo {
        qsizetype strokeIndex = -1;
        QRectF bounds;
        bool isAccessory = false;
    };

    QVector<StrokeInfo> infos;
    infos.reserve(strokes.size());
    QVector<double> bodyHeights;
    QVector<double> allSpans;

    for (qsizetype i = 0; i < strokes.size(); ++i) {
        const Stroke& s = strokes[i];
        if (!selectedIds.contains(s.id) || !isRecognizableInkTool(s.tool) || s.points.isEmpty())
            continue;

        QRectF b;
        if (!computeExactStrokeBounds(s, b))
            continue;

        infos.append({i, b, false});
        const double w = std::max(0.0, b.width());
        const double h = std::max(0.0, b.height());
        if (h >= 4.0 && h >= w * 0.25)
            bodyHeights.append(h);
        allSpans.append(std::max(w, h));
    }

    if (infos.isEmpty())
        return {};

    double medianBodyH = 28.0;
    if (!bodyHeights.isEmpty())
        medianBodyH = medianValue(bodyHeights);
    else if (!allSpans.isEmpty())
        medianBodyH = medianValue(allSpans);
    medianBodyH = std::clamp(medianBodyH, 10.0, 240.0);

    // Fase A: clasificar accesorios (puntos, tildes, barras) y asociarlos a su trazo cuerpo.
    struct StrokeCluster {
        QVector<qsizetype> strokeIndices;
        QRectF fullBounds;
        QRectF bodyBounds;
        bool hasBody = false;
    };

    QVector<StrokeCluster> bodyClusters;
    QVector<qsizetype> accessoryPositions;
    bodyClusters.reserve(infos.size());

    for (qsizetype i = 0; i < infos.size(); ++i) {
        const QRectF& b = infos[i].bounds;
        const double w = std::max(0.0, b.width());
        const double h = std::max(0.0, b.height());
        const bool isDot = (std::max(w, h) <= medianBodyH * 0.42);
        const bool isAccent = (w <= medianBodyH * 0.95 && h <= medianBodyH * 0.45);
        const bool isBar = (w > h * 1.9 && h <= medianBodyH * 0.42 && w <= medianBodyH * 1.8);
        infos[i].isAccessory = isDot || isAccent || isBar;

        if (infos[i].isAccessory) {
            accessoryPositions.append(i);
        } else {
            bodyClusters.append({{infos[i].strokeIndex}, b, b, true});
        }
    }

    QVector<StrokeCluster> clusters = bodyClusters;
    for (const qsizetype accPos : accessoryPositions) {
        const QRectF& ab = infos[accPos].bounds;
        const double accCx = ab.center().x();

        qsizetype bestClusterIdx = -1;
        double bestScore = std::numeric_limits<double>::infinity();

        for (qsizetype cIdx = 0; cIdx < bodyClusters.size(); ++cIdx) {
            const QRectF& bb = bodyClusters[cIdx].bodyBounds;
            const double xTol = std::max(bb.width() * 0.45, medianBodyH * 0.65);
            if (accCx < bb.left() - xTol || accCx > bb.right() + xTol)
                continue;

            double distY = 0.0;
            if (ab.bottom() < bb.top())
                distY = bb.top() - ab.bottom();
            else if (ab.top() > bb.bottom())
                distY = ab.top() - bb.bottom();

            if (distY > medianBodyH * 1.65)
                continue;

            double dx = 0.0;
            if (accCx < bb.left())
                dx = bb.left() - accCx;
            else if (accCx > bb.right())
                dx = accCx - bb.right();

            // Preferencia por accesorios encima o cruzando el cuerpo frente a los situados debajo.
            const double belowPenalty = (ab.top() > bb.bottom()) ? (medianBodyH * 0.55) : 0.0;
            const double score = distY + dx * 1.2 + 0.1 * std::abs(accCx - bb.center().x()) + belowPenalty;
            if (score < bestScore) {
                bestScore = score;
                bestClusterIdx = cIdx;
            }
        }

        if (bestClusterIdx >= 0) {
            clusters[bestClusterIdx].strokeIndices.append(infos[accPos].strokeIndex);
            clusters[bestClusterIdx].fullBounds = clusters[bestClusterIdx].fullBounds.united(ab);
        } else {
            clusters.append({{infos[accPos].strokeIndex}, ab, ab, false});
        }
    }

    // Fase B: agrupar clusters en renglones ordenados por Y.
    std::sort(clusters.begin(), clusters.end(), [](const StrokeCluster& a, const StrokeCluster& b) {
        if (a.bodyBounds.center().y() != b.bodyBounds.center().y())
            return a.bodyBounds.center().y() < b.bodyBounds.center().y();
        return a.bodyBounds.left() < b.bodyBounds.left();
    });

    // Renglones por vecindad local (componentes conexas): dos grupos de trazos pertenecen al
    // mismo renglón si se solapan bien en vertical y están cerca en horizontal, medido con SU
    // propia altura. Así conviven tamaños de letra distintos en la misma selección, y ni los
    // paréntesis ni las colas de "y"/"g" encadenan renglones vecinos; columnas separadas por
    // un hueco grande quedan como renglones distintos.
    const qsizetype clusterCount = clusters.size();
    QVector<qsizetype> parent(clusterCount);
    for (qsizetype i = 0; i < clusterCount; ++i)
        parent[i] = i;
    auto findRoot = [&parent](qsizetype x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    auto unite = [&](qsizetype a, qsizetype b) {
        a = findRoot(a);
        b = findRoot(b);
        if (a != b)
            parent[std::max(a, b)] = std::min(a, b);
    };

    auto clusterH = [medianBodyH](const StrokeCluster& c) {
        return std::max(c.bodyBounds.height(), medianBodyH * 0.25);
    };
    auto horizontalGap = [](const QRectF& a, const QRectF& b) {
        if (a.right() < b.left())
            return b.left() - a.right();
        if (b.right() < a.left())
            return a.left() - b.right();
        return 0.0;
    };

    // Paso 1: enlazar cuerpos (no accesorios sueltos) con criterio estricto.
    for (qsizetype i = 0; i < clusterCount; ++i) {
        const StrokeCluster& a = clusters[i];
        if (!a.hasBody)
            continue;
        const double ha = clusterH(a);
        for (qsizetype j = i + 1; j < clusterCount; ++j) {
            const StrokeCluster& b = clusters[j];
            if (!b.hasBody)
                continue;
            const double hb = clusterH(b);
            const double hSmall = std::min(ha, hb);
            const double hLarge = std::max(ha, hb);
            const double overlapY = std::min(a.bodyBounds.bottom(), b.bodyBounds.bottom())
                                    - std::max(a.bodyBounds.top(), b.bodyBounds.top());
            if (overlapY < hSmall * 0.6)
                continue;
            if (std::abs(a.bodyBounds.center().y() - b.bodyBounds.center().y()) > hLarge * 0.5)
                continue;
            if (horizontalGap(a.fullBounds, b.fullBounds) > 1.25 * (ha + hb))
                continue;
            unite(i, j);
        }
    }

    auto buildComponents = [&]() {
        QHash<qsizetype, QVector<qsizetype>> byRoot;
        for (qsizetype i = 0; i < clusterCount; ++i)
            byRoot[findRoot(i)].append(i);
        return byRoot;
    };

    struct CompInfo {
        qsizetype root = -1;
        QRectF bounds;
        double typicalH = 0.0;
        double bandCy = 0.0;
        int size = 0;
    };
    auto buildCompInfos = [&]() {
        const auto comps = buildComponents();
        QVector<CompInfo> out;
        for (auto it = comps.constBegin(); it != comps.constEnd(); ++it) {
            CompInfo ci;
            ci.root = it.key();
            QVector<double> hs;
            QVector<double> cys;
            for (const qsizetype idx : it.value()) {
                ci.bounds = ci.bounds.isNull() ? clusters[idx].fullBounds
                                               : ci.bounds.united(clusters[idx].fullBounds);
                if (clusters[idx].hasBody) {
                    hs.append(clusterH(clusters[idx]));
                    cys.append(clusters[idx].bodyBounds.center().y());
                }
            }
            ci.typicalH = hs.isEmpty() ? clusterH(clusters[it.value().front()]) : medianValue(hs);
            ci.bandCy = cys.isEmpty() ? ci.bounds.center().y() : medianValue(cys);
            ci.size = int(it.value().size());
            out.append(ci);
        }
        return out;
    };

    // Paso 2: componentes "menores" (exponentes, subíndices, accesorios, signos sueltos) se
    // cuelgan de la componente mayor más cercana con la que se solapan verticalmente.
    {
        QVector<CompInfo> infosC = buildCompInfos();
        std::sort(infosC.begin(), infosC.end(), [](const CompInfo& a, const CompInfo& b) {
            return a.size < b.size;
        });
        for (const CompInfo& smallComp : infosC) {
            if (smallComp.size > 2)
                continue;
            qsizetype bestRoot = -1;
            double bestScore = std::numeric_limits<double>::infinity();
            for (const CompInfo& big : infosC) {
                if (big.root == smallComp.root || big.size < smallComp.size || big.size < 2)
                    continue;
                if (findRoot(big.root) == findRoot(smallComp.root))
                    continue;
                const double bandH = big.typicalH;
                const QRectF& sb = smallComp.bounds;
                const QRectF& bb = big.bounds;
                const double bandTop = bb.top() - bandH * 0.6;
                const double bandBottom = bb.bottom() + bandH * 0.4;
                const double overlapY = std::min(sb.bottom(), bandBottom) - std::max(sb.top(), bandTop);
                if (overlapY < std::max(sb.height(), 1.0) * 0.5)
                    continue;
                const double gap = horizontalGap(sb, bb);
                if (gap > bandH * 1.5)
                    continue;
                const double dy = std::abs(sb.center().y() - bb.center().y()) / std::max(bandH, 1.0);
                const double score = dy + gap / std::max(bandH, 1.0);
                if (score < bestScore) {
                    bestScore = score;
                    bestRoot = big.root;
                }
            }
            if (bestRoot >= 0)
                unite(bestRoot, smallComp.root);
        }
    }

    // Paso 3: fusionar trozos de un mismo renglón escritos con espacios amplios
    // ("(x+y)²   =   x² + 2xy"), siempre que compartan franja y el hueco no sea de columna.
    for (int iter = 0; iter < 8; ++iter) {
        const QVector<CompInfo> infosC = buildCompInfos();
        bool merged = false;
        for (qsizetype i = 0; i < infosC.size() && !merged; ++i) {
            for (qsizetype j = i + 1; j < infosC.size() && !merged; ++j) {
                const CompInfo& a = infosC[i];
                const CompInfo& b = infosC[j];
                const double tH = std::max(a.typicalH, b.typicalH);
                const double tHmin = std::min(a.typicalH, b.typicalH);
                if (tHmin < tH * 0.45)
                    continue; // tamaños de letra muy distintos: probablemente otro bloque
                if (std::abs(a.bandCy - b.bandCy) > tH * 0.5)
                    continue;
                if (horizontalGap(a.bounds, b.bounds) > tH * 3.0)
                    continue;
                unite(a.root, b.root);
                merged = true;
            }
        }
        if (!merged)
            break;
    }

    struct LineAccumulator {
        QVector<StrokeCluster> clusters;
    };
    QVector<LineAccumulator> lines;
    {
        const auto comps = buildComponents();
        QVector<qsizetype> roots = comps.keys().toVector();
        std::sort(roots.begin(), roots.end());
        for (const qsizetype r : roots) {
            LineAccumulator acc;
            for (const qsizetype idx : comps.value(r))
                acc.clusters.append(clusters[idx]);
            lines.append(std::move(acc));
        }
    }

    QHash<qsizetype, QRectF> strokeBoundsMap;
    strokeBoundsMap.reserve(infos.size());
    for (const StrokeInfo& info : infos)
        strokeBoundsMap.insert(info.strokeIndex, info.bounds);

    QVector<HandwritingLineGroup> result;
    result.reserve(lines.size());

    constexpr double kMinAngleRad = 1.5 * std::numbers::pi / 180.0;
    constexpr double kMaxAngleRad = 18.0 * std::numbers::pi / 180.0;

    for (const LineAccumulator& acc : lines) {
        HandwritingLineGroup group;
        QVector<double> lineBodyHs;
        QVector<QPointF> bodyBottoms;

        for (const StrokeCluster& c : acc.clusters) {
            for (const qsizetype sIdx : c.strokeIndices)
                group.strokeIndices.append(sIdx);
            if (c.hasBody) {
                if (c.bodyBounds.height() >= 4.0)
                    lineBodyHs.append(c.bodyBounds.height());
                bodyBottoms.append(QPointF(c.bodyBounds.center().x(), c.bodyBounds.bottom()));
            }
        }

        if (group.strokeIndices.isEmpty())
            continue;

        std::sort(group.strokeIndices.begin(), group.strokeIndices.end(),
                  [&strokeBoundsMap](qsizetype a, qsizetype b) {
                      const QRectF& ra = strokeBoundsMap[a];
                      const QRectF& rb = strokeBoundsMap[b];
                      if (ra.left() != rb.left())
                          return ra.left() < rb.left();
                      if (ra.top() != rb.top())
                          return ra.top() < rb.top();
                      return a < b;
                  });

        QRectF unionBounds = strokeBoundsMap[group.strokeIndices.front()];
        for (qsizetype i = 1; i < group.strokeIndices.size(); ++i)
            unionBounds = unionBounds.united(strokeBoundsMap[group.strokeIndices[i]]);
        group.worldBounds = unionBounds;

        const double rawEstH = !lineBodyHs.isEmpty() ? medianValue(lineBodyHs) : medianBodyH;
        group.estimatedBodyHeight = std::clamp(rawEstH, 8.0, 240.0);

        // Fase C: estimación de pendiente con Theil-Sen sobre bottomCenter() de cuerpos.
        if (bodyBottoms.size() >= 3 && group.worldBounds.width() > group.estimatedBodyHeight * 2.2) {
            std::sort(bodyBottoms.begin(), bodyBottoms.end(), [](const QPointF& a, const QPointF& b) {
                return a.x() < b.x();
            });
            const double minDx = std::max(4.0, group.estimatedBodyHeight * 0.25);
            QVector<double> slopes;
            slopes.reserve(bodyBottoms.size() * (bodyBottoms.size() - 1) / 2);
            for (qsizetype i = 0; i < bodyBottoms.size(); ++i) {
                for (qsizetype j = i + 1; j < bodyBottoms.size(); ++j) {
                    const double dx = bodyBottoms[j].x() - bodyBottoms[i].x();
                    if (dx < minDx)
                        continue;
                    slopes.append((bodyBottoms[j].y() - bodyBottoms[i].y()) / dx);
                }
            }
            if (!slopes.isEmpty()) {
                const double angleRad = std::atan(medianValue(slopes));
                if (std::abs(angleRad) > kMinAngleRad && std::abs(angleRad) <= kMaxAngleRad)
                    group.baselineAngleRad = std::clamp(angleRad, -kMaxAngleRad, kMaxAngleRad);
            }
        }

        result.append(std::move(group));
    }

    std::sort(result.begin(), result.end(), [](const HandwritingLineGroup& a, const HandwritingLineGroup& b) {
        if (a.worldBounds.center().y() != b.worldBounds.center().y())
            return a.worldBounds.center().y() < b.worldBounds.center().y();
        return a.worldBounds.left() < b.worldBounds.left();
    });

    return result;
}

namespace {

QImage rasterizeLineImpl(const QVector<Stroke>& strokes,
                         const HandwritingLineGroup& line,
                         double strokeThicknessScale,
                         int targetHeight,
                         double verticalMarginFrac,
                         int sideMarginPx,
                         double thicknessRatio,
                         double minStrokePx,
                         double maxStrokePx,
                         int minWidth,
                         int maxWidth,
                         bool alignWidth8) {
    if (line.strokeIndices.isEmpty())
        return {};

    QVector<QVector<QPointF>> rawStrokes;
    rawStrokes.reserve(line.strokeIndices.size());

    double rawMinX = std::numeric_limits<double>::infinity();
    double rawMinY = std::numeric_limits<double>::infinity();
    double rawMaxX = -std::numeric_limits<double>::infinity();
    double rawMaxY = -std::numeric_limits<double>::infinity();
    bool hasAnyPoint = false;

    for (const qsizetype idx : line.strokeIndices) {
        if (idx < 0 || idx >= strokes.size())
            continue;
        const Stroke& s = strokes[idx];
        QVector<QPointF> pts;
        pts.reserve(s.points.size());
        for (const StrokePoint& pt : s.points) {
            if (!isFinite(pt.x) || !isFinite(pt.y))
                continue;
            pts.append(QPointF(pt.x, pt.y));
            rawMinX = std::min(rawMinX, pt.x);
            rawMinY = std::min(rawMinY, pt.y);
            rawMaxX = std::max(rawMaxX, pt.x);
            rawMaxY = std::max(rawMaxY, pt.y);
            hasAnyPoint = true;
        }
        if (!pts.isEmpty())
            rawStrokes.append(std::move(pts));
    }

    if (!hasAnyPoint || rawStrokes.isEmpty())
        return {};

    const QPointF pivot = line.worldBounds.isValid() && !line.worldBounds.isNull()
                              ? line.worldBounds.center()
                              : QPointF(0.5 * (rawMinX + rawMaxX), 0.5 * (rawMinY + rawMaxY));

    const bool applyDeskew = std::abs(line.baselineAngleRad) > 0.02;
    const double theta = -line.baselineAngleRad;
    const double cosT = std::cos(theta);
    const double sinT = std::sin(theta);

    double rotMinX = std::numeric_limits<double>::infinity();
    double rotMinY = std::numeric_limits<double>::infinity();
    double rotMaxX = -std::numeric_limits<double>::infinity();
    double rotMaxY = -std::numeric_limits<double>::infinity();

    for (QVector<QPointF>& pts : rawStrokes) {
        for (QPointF& p : pts) {
            if (applyDeskew) {
                const double dx = p.x() - pivot.x();
                const double dy = p.y() - pivot.y();
                p = QPointF(pivot.x() + dx * cosT - dy * sinT,
                            pivot.y() + dx * sinT + dy * cosT);
            }
            rotMinX = std::min(rotMinX, p.x());
            rotMinY = std::min(rotMinY, p.y());
            rotMaxX = std::max(rotMaxX, p.x());
            rotMaxY = std::max(rotMaxY, p.y());
        }
    }

    // Compactar huecos horizontales excesivos entre palabras (pizarra infinita) para evitar
    // que TrOCR alucine símbolos/dígitos en espacios en blanco muy largos.
    const double initialRotH = std::max(rotMaxY - rotMinY, 1.0);
    const double refBodyH = (line.estimatedBodyHeight > 0.0) ? line.estimatedBodyHeight : initialRotH;
    const double maxWordGap = std::max(refBodyH * 1.15, initialRotH * 0.62);
    const double targetWordGap = std::max(refBodyH * 0.58, initialRotH * 0.30);
    if (rawStrokes.size() >= 2 && maxWordGap > targetWordGap) {
        struct Span {
            qsizetype idx = 0;
            double minX = 0.0;
            double maxX = 0.0;
        };
        QVector<Span> spans;
        spans.reserve(rawStrokes.size());
        for (qsizetype i = 0; i < rawStrokes.size(); ++i) {
            double sMin = std::numeric_limits<double>::infinity();
            double sMax = -std::numeric_limits<double>::infinity();
            for (const QPointF& p : rawStrokes[i]) {
                sMin = std::min(sMin, p.x());
                sMax = std::max(sMax, p.x());
            }
            spans.append({i, sMin, sMax});
        }
        std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) {
            return a.minX < b.minX;
        });

        double runningMaxX = spans.front().maxX;
        double shiftX = 0.0;
        bool shifted = false;
        for (qsizetype i = 1; i < spans.size(); ++i) {
            const double gap = spans[i].minX - runningMaxX;
            if (gap > maxWordGap) {
                shiftX += (gap - targetWordGap);
                shifted = true;
            }
            if (shiftX > 0.0) {
                for (QPointF& p : rawStrokes[spans[i].idx])
                    p.rx() -= shiftX;
            }
            runningMaxX = std::max(runningMaxX, spans[i].maxX);
        }
        if (shifted) {
            rotMinX = std::numeric_limits<double>::infinity();
            rotMaxX = -std::numeric_limits<double>::infinity();
            for (const QVector<QPointF>& pts : rawStrokes) {
                for (const QPointF& p : pts) {
                    rotMinX = std::min(rotMinX, p.x());
                    rotMaxX = std::max(rotMaxX, p.x());
                }
            }
        }
    }

    const double rotW = std::max(rotMaxX - rotMinX, 1.0);
    const double rotH = std::max(rotMaxY - rotMinY, 1.0);

    const double usableVertFrac = std::clamp(1.0 - 2.0 * verticalMarginFrac, 0.2, 0.95);
    const int totalSidePad = sideMarginPx * 2;
    double scale = (double(targetHeight) * usableVertFrac) / std::max(rotH, 1.0);
    const int rawW = std::clamp(int(std::ceil(rotW * scale)) + totalSidePad, minWidth, maxWidth);
    const int imgW = alignWidth8
                         ? std::clamp(((rawW + 7) / 8) * 8, minWidth, maxWidth)
                         : rawW;

    if (rotW * scale > double(imgW - totalSidePad))
        scale = double(imgW - totalSidePad) / rotW;

    const double offsetX = (double(imgW) - rotW * scale) * 0.5 - rotMinX * scale;
    const double offsetY = (double(targetHeight) - rotH * scale) * 0.5 - rotMinY * scale;

    const double estBodyH = (line.estimatedBodyHeight > 0.0) ? line.estimatedBodyHeight : rotH;
    const double bodyPx = std::max(estBodyH * scale, 12.0);
    const double strokePx = std::clamp(bodyPx * thicknessRatio * strokeThicknessScale,
                                       minStrokePx,
                                       maxStrokePx);

    QImage img(imgW, targetHeight, QImage::Format_RGB888);
    img.fill(Qt::white);

    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QPen inkPen(Qt::black, strokePx, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

    for (const QVector<QPointF>& pts : rawStrokes) {
        QVector<QPointF> mapped;
        mapped.reserve(pts.size());
        for (const QPointF& p : pts)
            mapped.append(QPointF(p.x() * scale + offsetX, p.y() * scale + offsetY));

        if (mapped.size() == 1) {
            const double r = std::max(1.4, strokePx * 0.55);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::black);
            painter.drawEllipse(mapped.front(), r, r);
            continue;
        }

        painter.setBrush(Qt::NoBrush);
        painter.setPen(inkPen);
        QPainterPath path;
        path.moveTo(mapped.front());
        if (mapped.size() == 2) {
            path.lineTo(mapped[1]);
        } else {
            for (qsizetype i = 1; i + 1 < mapped.size(); ++i) {
                const QPointF mid = 0.5 * (mapped[i] + mapped[i + 1]);
                path.quadTo(mapped[i], mid);
            }
            path.lineTo(mapped.back());
        }
        painter.drawPath(path);
    }

    painter.end();
    return img;
}

QImage rasterizeLineForTrOcr(const QVector<Stroke>& strokes,
                             const HandwritingLineGroup& line,
                             double strokeThicknessScale = 1.0) {
    return rasterizeLineImpl(strokes,
                             line,
                             strokeThicknessScale,
                             kTrOcrLineRasterHeight,
                             0.14,
                             24,
                             0.095,
                             2.8,
                             6.5,
                             kTrOcrMinRasterWidth,
                             kTrOcrMaxRasterWidth,
                             false);
}

} // namespace

QImage HandwritingOcrEngine::rasterizeLineForOcr(const QVector<Stroke>& strokes,
                                                 const HandwritingLineGroup& line,
                                                 double strokeThicknessScale) {
    return rasterizeLineImpl(strokes,
                             line,
                             strokeThicknessScale,
                             kDefaultRecHeight,
                             0.16,
                             20,
                             0.082,
                             1.8,
                             3.8,
                             kMinRecWidth,
                             kMaxRecWidth,
                             true);
}

QVector<CtcDecodeCandidate> HandwritingOcrEngine::decodeCtcSequence(const float* data,
                                                                    int seqLen,
                                                                    int numClasses,
                                                                    const QStringList& charset,
                                                                    bool alreadySoftmaxed,
                                                                    int beamWidth,
                                                                    int maxCandidates) {
    if (!data || seqLen <= 0 || numClasses <= 1 || charset.isEmpty())
        return {};

    const int effBeamWidth = std::clamp(beamWidth, 1, 32);
    const int effMaxCandidates = std::clamp(maxCandidates, 1, 16);
    const int topK = std::min(numClasses, 16);

    struct BeamState {
        double pBlank = kNegInf;
        double pNonBlank = kNegInf;
        double bestPathScore = kNegInf;
        double emittedLogProbSum = 0.0;
        int emittedCount = 0;

        double total() const { return logSumExp(pBlank, pNonBlank); }
    };

    using PrefixSeq = std::vector<int>;
    std::map<PrefixSeq, BeamState> beam;
    beam.emplace(PrefixSeq{}, BeamState{0.0, kNegInf, 0.0, 0.0, 0});

    std::vector<double> logProbs(static_cast<size_t>(numClasses), kNegInf);
    std::vector<int> classIndices(static_cast<size_t>(numClasses), 0);
    std::iota(classIndices.begin(), classIndices.end(), 0);

    for (int t = 0; t < seqLen; ++t) {
        const float* row = data + size_t(t) * size_t(numClasses);

        if (alreadySoftmaxed) {
            for (int c = 0; c < numClasses; ++c)
                logProbs[size_t(c)] = std::log(std::max(double(row[c]), 1e-12));
        } else {
            double maxVal = double(row[0]);
            for (int c = 1; c < numClasses; ++c)
                maxVal = std::max(maxVal, double(row[c]));
            double sumExp = 0.0;
            for (int c = 0; c < numClasses; ++c)
                sumExp += std::exp(double(row[c]) - maxVal);
            const double logZ = maxVal + std::log(std::max(sumExp, 1e-12));
            for (int c = 0; c < numClasses; ++c)
                logProbs[size_t(c)] = double(row[c]) - logZ;
        }

        std::partial_sort(classIndices.begin(),
                          classIndices.begin() + topK,
                          classIndices.end(),
                          [&logProbs](int a, int b) {
                              return logProbs[size_t(a)] > logProbs[size_t(b)];
                          });

        bool hasBlankInTopK = false;
        std::vector<int> stepClasses;
        stepClasses.reserve(size_t(topK) + 1);
        for (int i = 0; i < topK; ++i) {
            const int c = classIndices[size_t(i)];
            stepClasses.push_back(c);
            if (c == 0)
                hasBlankInTopK = true;
        }
        if (!hasBlankInTopK)
            stepClasses.push_back(0);

        std::map<PrefixSeq, BeamState> nextBeam;

        for (const auto& [seq, state] : beam) {
            const double pTotal = state.total();

            for (const int c : stepClasses) {
                const double lp = logProbs[size_t(c)];
                if (c == 0) {
                    BeamState& dst = nextBeam[seq];
                    const double pathScore = pTotal + lp;
                    dst.pBlank = logSumExp(dst.pBlank, pathScore);
                    if (pathScore > dst.bestPathScore) {
                        dst.bestPathScore = pathScore;
                        dst.emittedLogProbSum = state.emittedLogProbSum;
                        dst.emittedCount = state.emittedCount;
                    }
                    continue;
                }

                if (c < 0 || c >= charset.size() || charset[c].isEmpty())
                    continue;

                if (!seq.empty() && seq.back() == c) {
                    // Extensión tras blank -> carácter repetido válido (p. ej. "ll", "rr", "ee").
                    if (state.pBlank > kNegInf) {
                        PrefixSeq nextSeq = seq;
                        nextSeq.push_back(c);
                        BeamState& dstNew = nextBeam[nextSeq];
                        const double pathScore = state.pBlank + lp;
                        dstNew.pNonBlank = logSumExp(dstNew.pNonBlank, pathScore);
                        if (pathScore > dstNew.bestPathScore) {
                            dstNew.bestPathScore = pathScore;
                            dstNew.emittedLogProbSum = state.emittedLogProbSum + lp;
                            dstNew.emittedCount = state.emittedCount + 1;
                        }
                    }
                    // Colapso sin blank intermedio -> mantiene el prefijo actual.
                    if (state.pNonBlank > kNegInf) {
                        BeamState& dstSame = nextBeam[seq];
                        const double pathScore = state.pNonBlank + lp;
                        dstSame.pNonBlank = logSumExp(dstSame.pNonBlank, pathScore);
                        if (pathScore > dstSame.bestPathScore) {
                            dstSame.bestPathScore = pathScore;
                            dstSame.emittedLogProbSum = state.emittedLogProbSum;
                            dstSame.emittedCount = state.emittedCount;
                        }
                    }
                } else {
                    PrefixSeq nextSeq = seq;
                    nextSeq.push_back(c);
                    BeamState& dstNew = nextBeam[nextSeq];
                    const double pathScore = pTotal + lp;
                    dstNew.pNonBlank = logSumExp(dstNew.pNonBlank, pathScore);
                    if (pathScore > dstNew.bestPathScore) {
                        dstNew.bestPathScore = pathScore;
                        dstNew.emittedLogProbSum = state.emittedLogProbSum + lp;
                        dstNew.emittedCount = state.emittedCount + 1;
                    }
                }
            }
        }

        std::vector<std::pair<PrefixSeq, BeamState>> ranked;
        ranked.reserve(nextBeam.size());
        for (auto& kv : nextBeam)
            ranked.emplace_back(std::move(kv.first), kv.second);

        const size_t keep = std::min(size_t(effBeamWidth), ranked.size());
        std::partial_sort(ranked.begin(),
                          ranked.begin() + std::ptrdiff_t(keep),
                          ranked.end(),
                          [](const auto& a, const auto& b) {
                              return a.second.total() > b.second.total();
                          });

        beam.clear();
        for (size_t i = 0; i < keep; ++i)
            beam.emplace(std::move(ranked[i].first), ranked[i].second);
    }

    std::vector<std::pair<PrefixSeq, BeamState>> finalRanked;
    finalRanked.reserve(beam.size());
    for (auto& kv : beam)
        finalRanked.emplace_back(std::move(kv.first), kv.second);

    std::sort(finalRanked.begin(), finalRanked.end(), [](const auto& a, const auto& b) {
        return a.second.total() > b.second.total();
    });

    QVector<CtcDecodeCandidate> out;
    out.reserve(effMaxCandidates);
    QSet<QString> seenTexts;

    for (const auto& [seq, state] : finalRanked) {
        QString rawText;
        rawText.reserve(qsizetype(seq.size()));
        for (const int id : seq) {
            if (id > 0 && id < charset.size())
                rawText.append(charset[id]);
        }
        const QString cleaned = cleanRecognizedText(rawText);
        if (cleaned.isEmpty() || seenTexts.contains(cleaned))
            continue;
        seenTexts.insert(cleaned);

        const double totalLogProb = state.total();
        if (!out.isEmpty() && totalLogProb < out.first().logProb - 2.6)
            break;
        const double confidence = (state.emittedCount > 0)
                                      ? std::clamp(std::exp(state.emittedLogProbSum / double(state.emittedCount)),
                                                   0.0,
                                                   1.0)
                                      : 0.0;

        out.append({cleaned, totalLogProb, confidence});
        if (out.size() >= effMaxCandidates)
            break;
    }

    return out;
}

HandwritingOcrResult HandwritingOcrEngine::recognizeLineImage(const QImage& image) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->recognizeLineImageLocked(image);
}

HandwritingOcrResult HandwritingOcrEngine::recognizeStrokes(const QVector<Stroke>& strokes,
                                                            const QSet<QString>& selectedIds) {
    QElapsedTimer timer;
    timer.start();

    const QVector<HandwritingLineGroup> groups = segmentStrokesIntoLines(strokes, selectedIds);
    if (groups.isEmpty()) {
        return {false, {}, {}, {}, 0.0, 0.0,
                QStringLiteral("No hay trazos válidos seleccionados."), int(timer.elapsed())};
    }

    QMutexLocker locker(&m_impl->mutex);
    QString err;
    if (!m_impl->modelLoaded && !m_impl->loadModelLocked({}, &err))
        return {false, {}, {}, {}, 0.0, 0.0, err, int(timer.elapsed())};

    HandwritingOcrResult result;
    result.lines.reserve(groups.size());

    QStringList primaryLines;
    QStringList rawLines;
    QVector<double> lineHeights;
    double confSum = 0.0;
    int recognizedLineCount = 0;

    auto rasterizeForBackend = [this, &strokes](const HandwritingLineGroup& group,
                                              double thicknessScale) -> QImage {
        if (m_impl->backend == HandwritingModelBackend::TrOcrSeq2Seq)
            return rasterizeLineForTrOcr(strokes, group, thicknessScale);
        return rasterizeLineForOcr(strokes, group, thicknessScale);
    };

    const SpellChecker& spellChecker = SpellChecker::instance();

    for (const HandwritingLineGroup& group : groups) {
        const QImage imgNormal = rasterizeForBackend(group, 1.0);
        HandwritingOcrResult best = m_impl->recognizeLineImageLocked(imgNormal);

        const double retryThreshold = (m_impl->backend == HandwritingModelBackend::TrOcrSeq2Seq) ? 0.50 : 0.65;
        if (!best.ok || best.text.trimmed().isEmpty() || best.averageConfidence < retryThreshold) {
            const QImage imgThicker = rasterizeForBackend(group, 1.35);
            const HandwritingOcrResult retry = m_impl->recognizeLineImageLocked(imgThicker);
            if (retry.ok && (!best.ok || retry.averageConfidence > best.averageConfidence))
                best = retry;
        }

        HandwritingLineResult lineRes;
        lineRes.worldBounds = group.worldBounds;
        lineRes.estimatedLineHeight = (group.estimatedBodyHeight > 0.0)
                                          ? group.estimatedBodyHeight
                                          : group.worldBounds.height();
        if (lineRes.estimatedLineHeight > 0.0)
            lineHeights.append(lineRes.estimatedLineHeight);

        if (best.ok && !best.text.trimmed().isEmpty()) {
            const QString rawCleaned = cleanRecognizedText(best.text);
            const QString userCorrected = cleanRecognizedText(applyUserCorrections(rawCleaned));
            const QString baseForSpell = userCorrected.isEmpty() ? rawCleaned : userCorrected;
            const QString spellCorrected = cleanRecognizedText(spellChecker.autocorrectOcrText(baseForSpell));
            lineRes.text = spellCorrected.isEmpty() ? baseForSpell : spellCorrected;
            lineRes.confidence = best.averageConfidence;

            auto addLineCandidate = [&lineRes](const QString& cand) {
                if (lineRes.candidates.size() >= 4 || cand.isEmpty())
                    return;
                if (!lineRes.candidates.contains(cand))
                    lineRes.candidates.append(cand);
            };

            addLineCandidate(lineRes.text);
            if (!userCorrected.isEmpty() && userCorrected != lineRes.text)
                addLineCandidate(userCorrected);
            if (rawCleaned != lineRes.text)
                addLineCandidate(rawCleaned);
            for (const QString& rawCand : best.candidates) {
                const QString cClean = cleanRecognizedText(rawCand);
                const QString cUser = cleanRecognizedText(applyUserCorrections(cClean));
                const QString cBase = cUser.isEmpty() ? cClean : cUser;
                const QString cSpell = cleanRecognizedText(spellChecker.autocorrectOcrText(cBase));
                addLineCandidate(cSpell);
                addLineCandidate(cUser);
                addLineCandidate(cClean);
            }

            primaryLines.append(lineRes.text);
            rawLines.append(rawCleaned);
            confSum += lineRes.confidence;
            ++recognizedLineCount;
        } else if (err.isEmpty() && !best.error.isEmpty()) {
            err = best.error;
        }

        result.lines.append(std::move(lineRes));
    }

    result.text = primaryLines.join(u'\n').trimmed();
    result.estimatedLineHeight = !lineHeights.isEmpty() ? medianValue(lineHeights) : 0.0;
    result.averageConfidence = (recognizedLineCount > 0)
                                   ? (confSum / double(recognizedLineCount))
                                   : 0.0;
    result.elapsedMs = int(timer.elapsed());

    if (result.text.isEmpty()) {
        result.ok = false;
        result.error = err.isEmpty()
                           ? QStringLiteral("No se pudo reconocer texto en los trazos seleccionados.")
                           : err;
        return result;
    }

    result.ok = true;
    auto addGlobalCandidate = [&result](const QString& cand) {
        if (result.candidates.size() >= 4 || cand.isEmpty())
            return;
        if (!result.candidates.contains(cand))
            result.candidates.append(cand);
    };

    addGlobalCandidate(result.text);

    const QString rawJoined = rawLines.join(u'\n').trimmed();
    if (!rawJoined.isEmpty() && rawJoined != result.text)
        addGlobalCandidate(rawJoined);

    // Variantes globales sustituyendo alternativas de los renglones menos confiables primero.
    QVector<qsizetype> nonEmptyLineOrder;
    for (qsizetype i = 0; i < result.lines.size(); ++i) {
        if (!result.lines[i].text.isEmpty() && result.lines[i].candidates.size() > 1)
            nonEmptyLineOrder.append(i);
    }
    std::sort(nonEmptyLineOrder.begin(), nonEmptyLineOrder.end(),
              [&result](qsizetype a, qsizetype b) {
                  return result.lines[a].confidence < result.lines[b].confidence;
              });

    for (const qsizetype lineIdx : nonEmptyLineOrder) {
        for (qsizetype cIdx = 1; cIdx < result.lines[lineIdx].candidates.size(); ++cIdx) {
            QStringList joined;
            for (qsizetype k = 0; k < result.lines.size(); ++k) {
                if (result.lines[k].text.isEmpty())
                    continue;
                joined.append((k == lineIdx) ? result.lines[lineIdx].candidates[cIdx]
                                             : result.lines[k].text);
            }
            addGlobalCandidate(joined.join(u'\n').trimmed());
            if (result.candidates.size() >= 4)
                break;
        }
        if (result.candidates.size() >= 4)
            break;
    }

    return result;
}

QString HandwritingOcrEngine::cleanRecognizedText(const QString& raw) {
    if (raw.isEmpty())
        return {};

    static const QRegularExpression kMultiSpaceRe(QStringLiteral("[ \\t\\r\\v\\f]+"));
    static const QRegularExpression kSpaceBeforePunctRe(QStringLiteral(" +([,.;:?!\\)\\]])"));
    static const QRegularExpression kSpaceAfterOpenRe(QStringLiteral("([¿¡\\(\\[]) +"));

    const QStringList rawLines = raw.split(u'\n');
    QStringList cleanedLines;
    cleanedLines.reserve(rawLines.size());

    for (QString line : rawLines) {
        // El decodificador byte-level puede emitir secuencias UTF-8 inválidas cuando el modelo
        // alucina; nunca mostrar el carácter de reemplazo al usuario.
        line.remove(QChar(0xFFFD));
        line.replace(kMultiSpaceRe, QStringLiteral(" "));
        line.replace(kSpaceBeforePunctRe, QStringLiteral("\\1"));
        line.replace(kSpaceAfterOpenRe, QStringLiteral("\\1"));
        cleanedLines.append(line.trimmed());
    }

    return cleanedLines.join(u'\n').trimmed();
}

void HandwritingOcrEngine::recordUserCorrection(const QString& fromText, const QString& toText) {
    const QStringList fromWords = extractWordCores(fromText);
    const QStringList toWords = extractWordCores(toText);
    if (fromWords.isEmpty() || fromWords.size() != toWords.size())
        return;

    auto settings = appSettings();
    settings->beginGroup(QStringLiteral("handwritingOcr/wordCorrections"));

    for (qsizetype i = 0; i < fromWords.size(); ++i) {
        const QString fromLower = fromWords[i].toLower();
        const QString toLower = toWords[i].toLower();
        if (fromLower == toLower || fromLower.size() < 2 || toLower.size() < 2)
            continue;

        const int maxDist = std::max(2, int(fromLower.size()) / 2);
        if (levenshteinDistance(fromLower, toLower) > maxDist)
            continue;

        const QString hexFrom = encodeWordKey(fromLower);
        const QString targetKey = hexFrom + QStringLiteral("/target");
        const QString countKey = hexFrom + QStringLiteral("/count");

        const QString currentTarget = settings->value(targetKey).toString();
        const int currentCount = settings->value(countKey, 0).toInt();

        if (currentTarget.isEmpty() || currentCount <= 0) {
            settings->setValue(targetKey, toLower);
            settings->setValue(countKey, 1);
        } else if (currentTarget == toLower) {
            settings->setValue(countKey, std::clamp(currentCount + 1, 1, 100));
        } else {
            const int nextCount = currentCount - 1;
            if (nextCount <= 0) {
                settings->setValue(targetKey, toLower);
                settings->setValue(countKey, 1);
            } else {
                settings->setValue(countKey, nextCount);
            }
        }

        // Evitar ciclos inversos si antes se aprendió toLower -> fromLower.
        const QString hexTo = encodeWordKey(toLower);
        const QString revTargetKey = hexTo + QStringLiteral("/target");
        const QString revCountKey = hexTo + QStringLiteral("/count");
        if (settings->value(revTargetKey).toString() == fromLower) {
            const int revCount = settings->value(revCountKey, 0).toInt() - 1;
            if (revCount <= 0)
                settings->remove(hexTo);
            else
                settings->setValue(revCountKey, revCount);
        }
    }

    settings->endGroup();
    settings->sync();
}

QString HandwritingOcrEngine::userCorrectionForWord(const QString& word) {
    const TokenParts parts = splitLeadingTrailingPunct(word.trimmed());
    if (parts.core.size() < 2)
        return {};

    auto settings = appSettings();
    settings->beginGroup(QStringLiteral("handwritingOcr/wordCorrections"));
    const QString hexKey = encodeWordKey(parts.core.toLower());
    const QString target = settings->value(hexKey + QStringLiteral("/target")).toString();
    const int count = settings->value(hexKey + QStringLiteral("/count"), 0).toInt();
    settings->endGroup();

    if (target.isEmpty() || count <= 0)
        return {};

    return parts.prefix + matchWordCasing(parts.core, target) + parts.suffix;
}

QString HandwritingOcrEngine::applyUserCorrections(const QString& text) {
    if (text.isEmpty())
        return text;

    QHash<QString, QString> corrections;
    {
        auto settings = appSettings();
        settings->beginGroup(QStringLiteral("handwritingOcr/wordCorrections"));
        const QStringList groups = settings->childGroups();
        corrections.reserve(groups.size());
        for (const QString& hexFrom : groups) {
            const QString target = settings->value(hexFrom + QStringLiteral("/target")).toString();
            const int count = settings->value(hexFrom + QStringLiteral("/count"), 0).toInt();
            if (count > 0 && !target.isEmpty()) {
                const QString fromLower = QString::fromUtf8(QByteArray::fromHex(hexFrom.toLatin1()));
                if (!fromLower.isEmpty())
                    corrections.insert(fromLower, target);
            }
        }
        settings->endGroup();
    }

    if (corrections.isEmpty())
        return text;

    QString out;
    out.reserve(text.size() + 16);

    qsizetype i = 0;
    const qsizetype n = text.size();
    while (i < n) {
        if (text[i].isSpace()) {
            const qsizetype start = i;
            while (i < n && text[i].isSpace())
                ++i;
            out.append(QStringView(text).mid(start, i - start));
            continue;
        }

        const qsizetype start = i;
        while (i < n && !text[i].isSpace())
            ++i;
        const QString tok = text.mid(start, i - start);
        const TokenParts parts = splitLeadingTrailingPunct(tok);
        if (parts.core.size() >= 2) {
            const auto it = corrections.constFind(parts.core.toLower());
            if (it != corrections.constEnd()) {
                out.append(parts.prefix);
                out.append(matchWordCasing(parts.core, it.value()));
                out.append(parts.suffix);
                continue;
            }
        }
        out.append(tok);
    }

    return out;
}

} // namespace finily
