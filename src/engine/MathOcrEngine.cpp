#include "MathOcrEngine.h"
#include "MathOcrInternal.h"

#include "MathRenderEngine.h"
#include "CachedFormulaDecoder.h"
#include "OnnxRuntimeLoader.h"
#include "core/Utils.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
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
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace finily {
namespace {
using namespace math_ocr_detail;

constexpr int kMaxGeneratedTokens = 256;
constexpr int kFastMaxGeneratedTokens = 64;
constexpr int kBeamWidth = 2;
constexpr int kModelAlternatives = 2;
constexpr double kLengthPenaltyAlpha = 0.6;
constexpr int kMaxExtraStepsAfterFirstEos = 2;
constexpr float kAdaptiveBeamSplitMargin = 1.8f;
constexpr float kLogitExpCutoff = 18.0f;

// Tabla inversa oficial de bytes_to_unicode() (GPT-2 / RoBERTa / TrOCR ByteLevel BPE).
const std::array<int16_t, 512>& byteLevelUnicodeToByteTable() {
    static const std::array<int16_t, 512> table = [] {
        std::array<int16_t, 512> t;
        t.fill(-1);
        std::array<bool, 256> direct{};
        for (int b = int('!'); b <= int('~'); ++b)
            direct[size_t(b)] = true;
        for (int b = 0xA1; b <= 0xAC; ++b)
            direct[size_t(b)] = true;
        for (int b = 0xAE; b <= 0xFF; ++b)
            direct[size_t(b)] = true;

        int n = 0;
        for (int b = 0; b < 256; ++b) {
            const int cp = direct[size_t(b)] ? b : (256 + n++);
            t[size_t(cp)] = static_cast<int16_t>(b);
        }
        return t;
    }();
    return table;
}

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


// Prepara la imagen RGB para el encoder (targetW x targetH):
// - Preserva la geometría 1:1 con letterboxing blanco cuando la relación de aspecto no es extrema.
// - Para fórmulas muy anchas o muy altas, acota la relación de aspecto con padding blanco antes de escalar.
QImage prepareImageForEncoder(const QImage& rgb, int targetW, int targetH) {
    if (rgb.width() == targetW && rgb.height() == targetH)
        return rgb;

    const double srcW = double(rgb.width());
    const double srcH = double(rgb.height());
    const double aspect = srcW / std::max(1.0, srcH);

    // Si la relación de aspecto es moderada (hasta ~2.1:1), letterbox puro a cuadrado para no deformar letras.
    constexpr double kPureLetterboxMaxAspect = 2.1;
    // Para fórmulas muy largas, añadir margen vertical hasta relación ~2.4:1 para evitar aplastamiento extremo.
    constexpr double kBoundedMaxAspect = 2.4;

    QImage prepared = rgb;
    if (aspect >= (1.0 / kPureLetterboxMaxAspect) && aspect <= kPureLetterboxMaxAspect) {
        const QImage scaled = rgb.scaled(targetW, targetH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QImage canvas(targetW, targetH, QImage::Format_RGB888);
        canvas.fill(Qt::white);
        QPainter p(&canvas);
        const int ox = (targetW - scaled.width()) / 2;
        const int oy = (targetH - scaled.height()) / 2;
        p.drawImage(ox, oy, scaled);
        p.end();
        return canvas;
    }

    if (aspect > kBoundedMaxAspect) {
        const int paddedH = int(std::ceil(srcW / kBoundedMaxAspect));
        QImage padded(rgb.width(), paddedH, QImage::Format_RGB888);
        padded.fill(Qt::white);
        QPainter p(&padded);
        p.drawImage(0, (paddedH - rgb.height()) / 2, rgb);
        p.end();
        prepared = padded;
    } else if (aspect < (1.0 / kBoundedMaxAspect)) {
        const int paddedW = int(std::ceil(srcH / kBoundedMaxAspect));
        QImage padded(paddedW, rgb.height(), QImage::Format_RGB888);
        padded.fill(Qt::white);
        QPainter p(&padded);
        p.drawImage((paddedW - rgb.width()) / 2, 0, rgb);
        p.end();
        prepared = padded;
    }

    QImage scaled = prepared.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (scaled.format() != QImage::Format_RGB888)
        scaled = scaled.convertToFormat(QImage::Format_RGB888);
    return scaled;
}

} // namespace

// --- MathOcrTokenizer ---

void MathOcrTokenizer::clear() {
    m_idToToken.clear();
    m_specialIds.clear();
    m_isByteLevel = true;
    m_padId = 0;
    m_bosId = 1;
    m_eosId = 2;
    m_unkId = 3;
}

bool MathOcrTokenizer::loadFromFile(const QString& filePath, QString* errorOut) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("No se pudo abrir tokenizer.json: %1").arg(filePath);
        return false;
    }
    return loadFromJson(f.readAll(), errorOut);
}

bool MathOcrTokenizer::loadFromJson(const QByteArray& jsonData, QString* errorOut) {
    clear();

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut)
            *errorOut = QStringLiteral("tokenizer.json inválido: %1").arg(parseError.errorString());
        return false;
    }

    const QJsonObject root = doc.object();
    const QJsonObject modelObj = root.value(QStringLiteral("model")).toObject();
    const QJsonValue vocabVal = modelObj.value(QStringLiteral("vocab"));

    bool sawByteLevelMarker = false;
    bool sawSentencePieceMarker = false;

    if (vocabVal.isObject()) {
        const QJsonObject vocabObj = vocabVal.toObject();
        m_idToToken.reserve(vocabObj.size());
        for (auto it = vocabObj.constBegin(); it != vocabObj.constEnd(); ++it) {
            const int64_t id = static_cast<int64_t>(it.value().toInteger(-1));
            if (id < 0)
                continue;
            const QString tok = it.key();
            m_idToToken.insert(id, tok);
            if (tok.contains(QChar(0x0120))) // 'Ġ'
                sawByteLevelMarker = true;
            if (tok.contains(QChar(0x2581))) // '▁'
                sawSentencePieceMarker = true;
        }
    } else if (vocabVal.isArray()) {
        // Formato SentencePiece Unigram: array de [token, score]
        const QJsonArray arr = vocabVal.toArray();
        m_idToToken.reserve(arr.size());
        for (int64_t id = 0; id < arr.size(); ++id) {
            const QJsonArray pair = arr[qsizetype(id)].toArray();
            if (pair.isEmpty())
                continue;
            const QString tok = pair[0].toString();
            m_idToToken.insert(id, tok);
            if (tok.contains(QChar(0x2581)))
                sawSentencePieceMarker = true;
        }
    }

    const QJsonArray addedTokens = root.value(QStringLiteral("added_tokens")).toArray();
    for (const QJsonValue& val : addedTokens) {
        const QJsonObject obj = val.toObject();
        const int64_t id = static_cast<int64_t>(obj.value(QStringLiteral("id")).toInteger(-1));
        const QString content = obj.value(QStringLiteral("content")).toString();
        if (id < 0 || content.isEmpty())
            continue;
        m_idToToken.insert(id, content);
        if (obj.value(QStringLiteral("special")).toBool(false))
            m_specialIds.insert(id);

        if (content == QLatin1String("<pad>")) {
            m_padId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("<s>") || content == QLatin1String("<bos>")) {
            m_bosId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("</s>") || content == QLatin1String("<eos>")) {
            m_eosId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("<unk>")) {
            m_unkId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("<mask>")) {
            m_specialIds.insert(id);
        }
    }

    // Garantizar defaults para los tokens especiales estándar si no estaban en added_tokens
    for (const int64_t id : {m_padId, m_bosId, m_eosId, m_unkId}) {
        const QString tok = m_idToToken.value(id);
        if (tok.startsWith(u'<') && tok.endsWith(u'>'))
            m_specialIds.insert(id);
    }

    const QString decoderType = root.value(QStringLiteral("decoder")).toObject().value(QStringLiteral("type")).toString();
    if (decoderType.compare(QLatin1String("ByteLevel"), Qt::CaseInsensitive) == 0) {
        m_isByteLevel = true;
    } else if (decoderType.compare(QLatin1String("Metaspace"), Qt::CaseInsensitive) == 0
               || decoderType.compare(QLatin1String("SentencePiece"), Qt::CaseInsensitive) == 0) {
        m_isByteLevel = false;
    } else {
        m_isByteLevel = !sawSentencePieceMarker || sawByteLevelMarker;
    }

    if (m_idToToken.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("El vocabulario de tokenizer.json está vacío.");
        return false;
    }
    return true;
}

QString MathOcrTokenizer::decode(const QVector<int64_t>& tokenIds, bool skipSpecialTokens) const {
    if (m_idToToken.isEmpty() || tokenIds.isEmpty())
        return {};

    if (m_isByteLevel) {
        const auto& u2b = byteLevelUnicodeToByteTable();
        QByteArray rawBytes;
        rawBytes.reserve(tokenIds.size() * 4);
        for (const int64_t id : tokenIds) {
            if (skipSpecialTokens && m_specialIds.contains(id))
                continue;
            const QString tok = m_idToToken.value(id);
            if (tok.isEmpty())
                continue;
            const QList<uint> codepoints = tok.toUcs4();
            for (const uint cp : codepoints) {
                if (cp < u2b.size() && u2b[cp] >= 0) {
                    rawBytes.append(static_cast<char>(static_cast<uint8_t>(u2b[cp])));
                } else {
                    const char32_t c32 = static_cast<char32_t>(cp);
                    rawBytes.append(QString::fromUcs4(&c32, 1).toUtf8());
                }
            }
        }
        return QString::fromUtf8(rawBytes).trimmed();
    }

    QString out;
    for (const int64_t id : tokenIds) {
        if (skipSpecialTokens && m_specialIds.contains(id))
            continue;
        QString tok = m_idToToken.value(id);
        if (tok.isEmpty())
            continue;
        tok.replace(QChar(0x2581), u' ');
        out.append(tok);
    }
    return out.trimmed();
}

// --- MathOcrEngine::Impl ---

struct MathOcrEngine::Impl {
    mutable QMutex mutex;
    OrtHandle<OrtSession> encoderSession;
    OrtHandle<OrtSession> decoderSession;

    QByteArray encoderInputName = QByteArrayLiteral("pixel_values");
    QByteArray encoderOutputName = QByteArrayLiteral("last_hidden_state");
    QByteArray decoderInputIdsName = QByteArrayLiteral("input_ids");
    QByteArray decoderEncHiddenName = QByteArrayLiteral("encoder_hidden_states");
    QByteArray decoderLogitsName = QByteArrayLiteral("logits");

    CachedFormulaDecoder cachedDecoder; // activo solo con TexTeller
    std::atomic<bool> readsWholeLines{false};
    MathOcrTokenizer tokenizer;
    QString loadedModelDir;
    std::atomic<bool> modelsLoadedAtomic{false};
    bool modelsLoaded = false;

    int inputWidth = kDefaultImageSize;
    int inputHeight = kDefaultImageSize;
    int inputChannels = 3;
    float rescaleFactor = 1.0f / 255.0f;
    std::array<float, 3> imageMean = {0.5f, 0.5f, 0.5f};
    std::array<float, 3> imageStd = {0.5f, 0.5f, 0.5f};
    std::array<float, 256> lutR{};
    std::array<float, 256> lutG{};
    std::array<float, 256> lutB{};
    std::vector<float> inputDataBuf;
    std::vector<float> encHiddenBatchBuf;
    std::vector<int64_t> idsFlatBuf;
    std::vector<float> stepLogitsBuf;
    int64_t decoderStartTokenId = 1;
    int64_t eosTokenId = 2;
    int64_t padTokenId = 0;
    int maxNewTokens = kMaxGeneratedTokens;

    ~Impl() {
        resetSessions();
    }

    void resetSessions() {
        decoderSession.reset();
        encoderSession.reset();
        cachedDecoder.clear();
        tokenizer.clear();
        // Las sesiones no son dueñas de los tensores de trabajo reutilizables.
        std::vector<float>().swap(inputDataBuf);
        std::vector<float>().swap(encHiddenBatchBuf);
        std::vector<int64_t>().swap(idsFlatBuf);
        std::vector<float>().swap(stepLogitsBuf);
        loadedModelDir.clear();
        modelsLoaded = false;
        modelsLoadedAtomic.store(false, std::memory_order_release);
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

    bool loadModelLocked(const QString& requestedDir, QString* errorOut) {
        const QString dirPath = requestedDir.isEmpty() ? MathOcrEngine::defaultModelDir() : requestedDir;
        const QString canonical = QFileInfo(dirPath).absoluteFilePath();
        if (modelsLoaded && loadedModelDir == canonical)
            return true;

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

        const QDir dir(canonical);
        const QString encoderPath = dir.filePath(QStringLiteral("encoder_model.onnx"));
        const QString decoderPath = dir.filePath(QStringLiteral("decoder_model.onnx"));
        const QString tokenizerPath = dir.filePath(QStringLiteral("tokenizer.json"));
        const QString configPath = dir.filePath(QStringLiteral("config.json"));
        const QString preprocPath = dir.filePath(QStringLiteral("preprocessor_config.json"));
        const QString genConfigPath = dir.filePath(QStringLiteral("generation_config.json"));

        for (const QString& req : {encoderPath, decoderPath, tokenizerPath, configPath}) {
            if (!fileNonEmpty(req)) {
                if (errorOut)
                    *errorOut = QStringLiteral("Falta el archivo requerido del modelo: %1").arg(req);
                return false;
            }
        }

        resetSessions();

        // Valores por defecto de pix2text-mfr-1.5
        inputWidth = kDefaultImageSize;
        inputHeight = kDefaultImageSize;
        inputChannels = 3;
        rescaleFactor = 1.0f / 255.0f;
        imageMean = {0.5f, 0.5f, 0.5f};
        imageStd = {0.5f, 0.5f, 0.5f};
        decoderStartTokenId = 1;
        eosTokenId = 2;
        padTokenId = 0;
        maxNewTokens = kMaxGeneratedTokens;

        if (!tokenizer.loadFromFile(tokenizerPath, errorOut)) {
            resetSessions();
            return false;
        }
        decoderStartTokenId = tokenizer.bosTokenId();
        eosTokenId = tokenizer.eosTokenId();
        padTokenId = tokenizer.padTokenId();

        int64_t decoderHeads = 0;
        int64_t decoderHeadSize = 0;
        QJsonObject cfgObj;
        if (readJsonFile(configPath, cfgObj)) {
            if (cfgObj.contains(QStringLiteral("decoder_start_token_id")))
                decoderStartTokenId = cfgObj.value(QStringLiteral("decoder_start_token_id")).toInteger(decoderStartTokenId);
            if (cfgObj.contains(QStringLiteral("eos_token_id")))
                eosTokenId = cfgObj.value(QStringLiteral("eos_token_id")).toInteger(eosTokenId);
            if (cfgObj.contains(QStringLiteral("pad_token_id")))
                padTokenId = cfgObj.value(QStringLiteral("pad_token_id")).toInteger(padTokenId);
            const QJsonObject decoderCfg = cfgObj.value(QStringLiteral("decoder")).toObject();
            decoderHeads = decoderCfg.value(QStringLiteral("decoder_attention_heads")).toInteger(0);
            if (decoderHeads > 0)
                decoderHeadSize = decoderCfg.value(QStringLiteral("d_model")).toInteger(0) / decoderHeads;
            const int encSize = cfgObj.value(QStringLiteral("encoder")).toObject().value(QStringLiteral("image_size")).toInt(0);
            if (encSize >= 32 && encSize <= 2048) {
                inputWidth = encSize;
                inputHeight = encSize;
            }
        }

        QJsonObject prepObj;
        if (QFileInfo::exists(preprocPath) && readJsonFile(preprocPath, prepObj)) {
            const QJsonObject sizeObj = prepObj.value(QStringLiteral("size")).toObject();
            const int w = sizeObj.value(QStringLiteral("width")).toInt(0);
            const int h = sizeObj.value(QStringLiteral("height")).toInt(0);
            if (w >= 32 && w <= 2048 && h >= 32 && h <= 2048) {
                inputWidth = w;
                inputHeight = h;
            }
            inputChannels = prepObj.value(QStringLiteral("num_channels")).toInt(3) == 1 ? 1 : 3;
            const bool doRescale = prepObj.value(QStringLiteral("do_rescale")).toBool(true);
            rescaleFactor = doRescale
                                ? float(prepObj.value(QStringLiteral("rescale_factor")).toDouble(1.0 / 255.0))
                                : 1.0f;
            const bool doNorm = prepObj.value(QStringLiteral("do_normalize")).toBool(true);
            if (doNorm) {
                const QJsonArray meanArr = prepObj.value(QStringLiteral("image_mean")).toArray();
                const QJsonArray stdArr = prepObj.value(QStringLiteral("image_std")).toArray();
                if (meanArr.size() == inputChannels) {
                    for (int i = 0; i < inputChannels; ++i)
                        imageMean[size_t(i)] = float(meanArr[i].toDouble(0.5));
                }
                if (stdArr.size() == inputChannels) {
                    for (int i = 0; i < inputChannels; ++i) {
                        const float v = float(stdArr[i].toDouble(0.5));
                        imageStd[size_t(i)] = (std::abs(v) > 1e-6f) ? v : 1.0f;
                    }
                }
            } else {
                imageMean = {0.0f, 0.0f, 0.0f};
                imageStd = {1.0f, 1.0f, 1.0f};
            }
        }

        QJsonObject genObj;
        if (QFileInfo::exists(genConfigPath) && readJsonFile(genConfigPath, genObj)) {
            if (genObj.contains(QStringLiteral("decoder_start_token_id")))
                decoderStartTokenId = genObj.value(QStringLiteral("decoder_start_token_id")).toInteger(decoderStartTokenId);
            else if (genObj.contains(QStringLiteral("bos_token_id")))
                decoderStartTokenId = genObj.value(QStringLiteral("bos_token_id")).toInteger(decoderStartTokenId);
            if (genObj.contains(QStringLiteral("eos_token_id")))
                eosTokenId = genObj.value(QStringLiteral("eos_token_id")).toInteger(eosTokenId);
            if (genObj.contains(QStringLiteral("pad_token_id")))
                padTokenId = genObj.value(QStringLiteral("pad_token_id")).toInteger(padTokenId);
            const int cfgMax = genObj.value(QStringLiteral("max_new_tokens")).toInt(kMaxGeneratedTokens);
            maxNewTokens = std::clamp(cfgMax, 16, kMaxGeneratedTokens);
        }

        // Opciones de sesión con hilos acotados y optimización completa
        OrtSessionOptions* rawOpts = nullptr;
        if (!ortCheck(api, api->CreateSessionOptions(&rawOpts), errorOut) || !rawOpts) {
            resetSessions();
            return false;
        }
        OrtHandle<OrtSessionOptions> opts(api->ReleaseSessionOptions, rawOpts);

#ifdef Q_OS_ANDROID
        const int threads = std::clamp(QThread::idealThreadCount() / 4, 1, 2);
#else
        const int threads = std::clamp(QThread::idealThreadCount() / 2, 1, 4);
#endif
        if (!ortCheck(api, api->SetIntraOpNumThreads(opts.get(), threads), errorOut)
            || !ortCheck(api, api->SetInterOpNumThreads(opts.get(), 1), errorOut)
            || !ortCheck(api, api->SetSessionExecutionMode(opts.get(), ORT_SEQUENTIAL), errorOut)
            || !ortCheck(api, api->SetSessionGraphOptimizationLevel(opts.get(), ORT_ENABLE_ALL), errorOut)
            || !ortCheck(api, api->DisableCpuMemArena(opts.get()), errorOut)) {
            resetSessions();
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
            resetSessions();
            return false;
        }
        encoderSession = OrtHandle<OrtSession>(api->ReleaseSession, rawEnc);

        OrtSession* rawDec = nullptr;
        if (!ortCheck(api, api->CreateSession(env, decPtr, opts.get(), &rawDec), errorOut) || !rawDec) {
            resetSessions();
            return false;
        }
        decoderSession = OrtHandle<OrtSession>(api->ReleaseSession, rawDec);

        QVector<QByteArray> encIns, encOuts, decIns, decOuts;
        if (!inspectSessionNames(api, encoderSession.get(), encIns, encOuts, errorOut)
            || !inspectSessionNames(api, decoderSession.get(), decIns, decOuts, errorOut)) {
            resetSessions();
            return false;
        }

        if (encIns.isEmpty() || encOuts.isEmpty() || decIns.size() < 2 || decOuts.isEmpty()) {
            if (errorOut)
                *errorOut = QStringLiteral("Las entradas/salidas ONNX no coinciden con encoder-decoder.");
            resetSessions();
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

        readsWholeLines = cachedDecoder.configure(decIns, decOuts, decoderHeads, decoderHeadSize);

        const float invStdR = 1.0f / imageStd[0];
        const float invStdG = 1.0f / imageStd[1];
        const float invStdB = 1.0f / imageStd[2];
        for (int v = 0; v < 256; ++v) {
            const float f = float(v) * rescaleFactor;
            lutR[size_t(v)] = (f - imageMean[0]) * invStdR;
            lutG[size_t(v)] = (f - imageMean[1]) * invStdG;
            lutB[size_t(v)] = (f - imageMean[2]) * invStdB;
        }
        loadedModelDir = canonical;
        modelsLoaded = true;
        modelsLoadedAtomic.store(true, std::memory_order_release);
        return true;
    }
};

// --- MathOcrEngine ---

MathOcrEngine& MathOcrEngine::instance() {
    static MathOcrEngine engine;
    return engine;
}

MathOcrEngine::MathOcrEngine() {
    // Garantiza que OnnxRuntimeLoader se construya antes y se destruya después que este singleton.
    (void)OnnxRuntimeLoader::instance();
    m_impl = std::make_unique<Impl>();
}

MathOcrEngine::~MathOcrEngine() = default;

QString MathOcrEngine::defaultModelDir() {
    const QString envOverride = qEnvironmentVariable("FINILY_MATH_MODEL_DIR").trimmed();
    if (!envOverride.isEmpty())
        return envOverride;
#ifdef Q_OS_ANDROID
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/models/pix2text-mfr-1.5");
#else
    QString genericData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (genericData.isEmpty())
        genericData = QDir::homePath() + QStringLiteral("/.local/share");
    return genericData + QStringLiteral("/Finily/models/texteller-3-int8");
#endif
}

bool MathOcrEngine::isRuntimeAvailable(QString* errorOut) const {
    return OnnxRuntimeLoader::instance().isAvailable(errorOut);
}

bool MathOcrEngine::isModelReady(const QString& modelDir) const {
    const QString dirPath = modelDir.isEmpty() ? defaultModelDir() : modelDir;
    const QDir dir(dirPath);
    if (!dir.exists())
        return false;
    return fileNonEmpty(dir.filePath(QStringLiteral("encoder_model.onnx")))
           && fileNonEmpty(dir.filePath(QStringLiteral("decoder_model.onnx")))
           && fileNonEmpty(dir.filePath(QStringLiteral("tokenizer.json")))
           && fileNonEmpty(dir.filePath(QStringLiteral("config.json")));
}

bool MathOcrEngine::isModelLoaded() const {
    return m_impl->modelsLoadedAtomic.load(std::memory_order_acquire);
}

bool MathOcrEngine::isLineMode() const {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->readsWholeLines;
}

bool MathOcrEngine::loadModel(const QString& modelDir, QString* errorOut) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->loadModelLocked(modelDir, errorOut);
}

void MathOcrEngine::unloadModel() {
    QMutexLocker locker(&m_impl->mutex);
    m_impl->resetSessions();
}

QImage MathOcrEngine::imageForModel(const QVector<Stroke>& strokes, const QSet<QString>& ids) {
    loadModel(); // el encuadre depende del modelo; si ya está cargado no hace nada
    return m_impl->readsWholeLines ? rasterizeStrokesForLines(strokes, ids) : rasterizeStrokesForOcr(strokes, ids);
}

MathOcrResult MathOcrEngine::recognizeImage(const QImage& image) {
    return recognizeImageInternal(image, false);
}

MathOcrResult MathOcrEngine::recognizeImageInternal(const QImage& image, bool fastMode) {
    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return {false, {}, QStringLiteral("Imagen vacía o inválida para OCR."), 0, {}};

    QElapsedTimer timer;
    timer.start();

    QMutexLocker locker(&m_impl->mutex);
    QString err;
    if (!m_impl->modelsLoaded && !m_impl->loadModelLocked({}, &err))
        return {false, {}, err, int(timer.elapsed()), {}};

    const int targetW = m_impl->inputWidth;
    const int targetH = m_impl->inputHeight;

    // Aplanar transparencia sobre blanco puro antes de normalizar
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

    rgb = prepareImageForEncoder(rgb, targetW, targetH);

    // Convertir RGB888 HWC -> tensor NCHW float32 [1, 3, H, W] reutilizando el buffer y LUTs.
    const size_t planeSize = size_t(targetW) * size_t(targetH);
    const size_t inputElems = size_t(m_impl->inputChannels) * planeSize;
    if (m_impl->inputDataBuf.size() != inputElems)
        m_impl->inputDataBuf.resize(inputElems);
    float* chR = m_impl->inputDataBuf.data();
    float* chG = m_impl->inputChannels == 3 ? chR + planeSize : nullptr;
    float* chB = m_impl->inputChannels == 3 ? chR + 2 * planeSize : nullptr;
    const auto& lutR = m_impl->lutR;
    const auto& lutG = m_impl->lutG;
    const auto& lutB = m_impl->lutB;

    for (int y = 0; y < targetH; ++y) {
        const uint8_t* row = rgb.constScanLine(y);
        const size_t rowOffset = size_t(y) * size_t(targetW);
        for (int x = 0; x < targetW; ++x) {
            const size_t idx = rowOffset + size_t(x);
            if (m_impl->inputChannels == 1) {
                const uint8_t lum = uint8_t((77u * row[3 * x + 0] + 150u * row[3 * x + 1] + 29u * row[3 * x + 2]) >> 8);
                chR[idx] = lutR[lum];
                continue;
            }
            chR[idx] = lutR[row[3 * x + 0]];
            chG[idx] = lutG[row[3 * x + 1]];
            chB[idx] = lutB[row[3 * x + 2]];
        }
    }

    auto& loader = OnnxRuntimeLoader::instance();
    const OrtApi* api = loader.api();
    OrtMemoryInfo* memInfo = loader.cpuMemoryInfo();
    if (!api || !memInfo)
        return {false, {}, QStringLiteral("ONNX Runtime no disponible."), int(timer.elapsed()), {}};

    const std::array<int64_t, 4> encShape = {1, int64_t(m_impl->inputChannels), int64_t(targetH), int64_t(targetW)};
    OrtValue* rawPixelTensor = nullptr;
    if (!ortCheck(api,
                  api->CreateTensorWithDataAsOrtValue(memInfo,
                                                       m_impl->inputDataBuf.data(),
                                                       m_impl->inputDataBuf.size() * sizeof(float),
                                                       encShape.data(),
                                                       encShape.size(),
                                                       ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                                                       &rawPixelTensor),
                  &err)
        || !rawPixelTensor) {
        return {false, {}, err, int(timer.elapsed()), {}};
    }
    OrtHandle<OrtValue> pixelTensor(api->ReleaseValue, rawPixelTensor);

    const char* encInputNames[] = {m_impl->encoderInputName.constData()};
    const char* encOutputNames[] = {m_impl->encoderOutputName.constData()};
    const OrtValue* encInputs[] = {pixelTensor.get()};
    OrtValue* rawEncHidden = nullptr;

    if (!ortCheck(api,
                  api->Run(m_impl->encoderSession.get(),
                           nullptr,
                           encInputNames,
                           encInputs,
                           1,
                           encOutputNames,
                           1,
                           &rawEncHidden),
                  &err)
        || !rawEncHidden) {
        return {false, {}, err, int(timer.elapsed()), {}};
    }
    OrtHandle<OrtValue> encoderHidden(api->ReleaseValue, rawEncHidden);

    if (m_impl->cachedDecoder.isActive()) {
        CachedFormulaDecoder::Request request;
        request.api = api;
        request.memory = memInfo;
        request.session = m_impl->decoderSession.get();
        request.encoded = encoderHidden.get();
        request.startToken = m_impl->decoderStartTokenId;
        request.endToken = m_impl->eosTokenId;
        request.padToken = m_impl->padTokenId;
        request.maxValidToken = m_impl->readsWholeLines ? 11500 : -1;
        request.maxTokens = fastMode
            ? std::min(m_impl->maxNewTokens, kFastMaxGeneratedTokens)
            : m_impl->maxNewTokens;
        request.alternatives = fastMode ? 0 : kModelAlternatives;
        QVector<QVector<int64_t>> readings;
        if (!m_impl->cachedDecoder.read(request, readings, &err))
            return {false, {}, err, int(timer.elapsed()), {}};
        QStringList valid;
        QString invalid;
        for (const QVector<int64_t>& tokens : std::as_const(readings)) {
            const QString latex = cleanRecognizedLatex(m_impl->tokenizer.decode(tokens, true));
            if (latex.isEmpty())
                continue;
            if (validateLatexFormula(latex))
                valid.append(latex);
            else if (invalid.isEmpty())
                invalid = latex;
        }
        if (valid.isEmpty() && !invalid.isEmpty())
            valid.append(invalid);
        if (valid.isEmpty())
            return {false, {}, QStringLiteral("No se pudo extraer ninguna fórmula válida."), int(timer.elapsed()), {}};
        const QString initialBest = valid.front();
        QStringList candidates = {initialBest};
        if (!fastMode) {
            for (const QString& other : buildConfusableAlternatives(initialBest, valid)) {
                if (!candidates.contains(other) && candidates.size() < math_ocr_detail::kMaxCandidates && validateLatexFormula(other))
                    candidates.append(other);
            }
            for (qsizetype i = 1; i < candidates.size(); ++i) {
                if (math_ocr_detail::userPreferenceScoreForTransition(candidates[0], candidates[i]) >= 2
                    && validateLatexFormula(candidates[i])) {
                    candidates.swapItemsAt(0, i);
                    break;
                }
            }
        }
        const QString best = candidates.front();
        return {true, best, {}, int(timer.elapsed()), candidates};
    }

    // Inspeccionar forma y buffer de encoder_hidden_states para replicarlo en batch durante Beam Search
    OrtTensorTypeAndShapeInfo* rawEncInfo = nullptr;
    if (!ortCheck(api, api->GetTensorTypeAndShape(encoderHidden.get(), &rawEncInfo), &err)
        || !rawEncInfo) {
        return {false, {}, err, int(timer.elapsed()), {}};
    }
    OrtHandle<OrtTensorTypeAndShapeInfo> encInfo(api->ReleaseTensorTypeAndShapeInfo, rawEncInfo);

    size_t encDimCount = 0;
    if (!ortCheck(api, api->GetDimensionsCount(encInfo.get(), &encDimCount), &err) || encDimCount < 2) {
        return {false, {}, QStringLiteral("Forma inválida de salida del encoder."), int(timer.elapsed()), {}};
    }
    std::vector<int64_t> encDims(encDimCount, 0);
    if (!ortCheck(api, api->GetDimensions(encInfo.get(), encDims.data(), encDimCount), &err))
        return {false, {}, err, int(timer.elapsed()), {}};

    size_t encSingleElems = 1;
    for (size_t d = 1; d < encDimCount; ++d) {
        if (encDims[d] <= 0)
            return {false, {}, QStringLiteral("Dimensiones vacías en encoder_hidden_states."), int(timer.elapsed()), {}};
        encSingleElems *= size_t(encDims[d]);
    }

    void* rawEncData = nullptr;
    if (!ortCheck(api, api->GetTensorMutableData(encoderHidden.get(), &rawEncData), &err) || !rawEncData)
        return {false, {}, err, int(timer.elapsed()), {}};
    const float* encHiddenSinglePtr = static_cast<const float*>(rawEncData);

    const int maxBeams = fastMode ? 1 : kBeamWidth;
    const int stepLimit = fastMode
        ? std::min(m_impl->maxNewTokens, kFastMaxGeneratedTokens)
        : m_impl->maxNewTokens;

    // Pre-replicar encoder_hidden_states solo si el modo usa > 1 beam (buffer persistente)
    std::vector<float>& encHiddenBatchBuf = m_impl->encHiddenBatchBuf;
    if (maxBeams > 1) {
        const size_t need = size_t(maxBeams) * encSingleElems;
        if (encHiddenBatchBuf.size() < need)
            encHiddenBatchBuf.resize(need);
        for (int b = 0; b < maxBeams; ++b) {
            std::copy_n(encHiddenSinglePtr, encSingleElems, encHiddenBatchBuf.data() + size_t(b) * encSingleElems);
        }
    }

    const char* decInputNames[] = {
        m_impl->decoderInputIdsName.constData(),
        m_impl->decoderEncHiddenName.constData(),
    };
    const char* decOutputNames[] = {m_impl->decoderLogitsName.constData()};

    bool decoderSupportsBatch = true;

    // Ejecuta un paso del decoder para `batchSize` secuencias de igual longitud `seqLen`
    // y llena `outLastLogits` con [batchSize * vocabSize] floats (último paso de cada beam).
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
                          api->Run(m_impl->decoderSession.get(),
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
                    *singleErr = QStringLiteral("Forma de logits inválida del decoder.");
                return false;
            }
            std::vector<int64_t> dims(dimCount, 0);
            if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), dims.data(), dimCount), singleErr))
                return false;

            const int64_t outSeqLen = dims[dimCount - 2];
            const int64_t vocabSize = dims[dimCount - 1];
            if (outSeqLen <= 0 || vocabSize <= 0) {
                if (singleErr)
                    *singleErr = QStringLiteral("Dimensiones vacías en logits del decoder.");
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

        // Intento batched [batchSize, seqLen] con encoder_hidden_states [batchSize, ...]
        std::vector<int64_t>& idsFlat = m_impl->idsFlatBuf;
        const size_t idsNeed = size_t(batchSize) * size_t(seqLen);
        if (idsFlat.size() < idsNeed)
            idsFlat.resize(idsNeed);
        for (int b = 0; b < batchSize; ++b) {
            std::copy_n(seqs[b].data(), size_t(seqLen), idsFlat.data() + size_t(b) * size_t(seqLen));
        }
        const std::array<int64_t, 2> idsShape = {int64_t(batchSize), seqLen};
        OrtValue* rawIdsTensor = nullptr;
        if (!ortCheck(api,
                      api->CreateTensorWithDataAsOrtValue(memInfo,
                                                           idsFlat.data(),
                                                           idsNeed * sizeof(int64_t),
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
                      api->Run(m_impl->decoderSession.get(),
                               nullptr,
                               decInputNames,
                               decInputs,
                               2,
                               decOutputNames,
                               1,
                               &rawLogits),
                      &batchErr)
            || !rawLogits) {
            // Fallback limpio si el ONNX del decoder no soporta batch > 1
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
                *stepErr = QStringLiteral("Forma de logits batched inválida del decoder.");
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
                *stepErr = QStringLiteral("Dimensiones inconsistentes en logits batched del decoder.");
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

    // Camino ultra-rápido greedy (SmartCalc y trozos grandes): argmax directo sobre el tensor de salida.
    if (fastMode) {
        QVector<int64_t> tokens;
        tokens.reserve(stepLimit + 1);
        tokens.append(m_impl->decoderStartTokenId);

        for (int step = 0; step < stepLimit; ++step) {
            const std::array<int64_t, 2> idsShape = {1, int64_t(tokens.size())};
            OrtValue* rawIdsTensor = nullptr;
            if (!ortCheck(api,
                          api->CreateTensorWithDataAsOrtValue(memInfo,
                                                               tokens.data(),
                                                               size_t(tokens.size()) * sizeof(int64_t),
                                                               idsShape.data(),
                                                               idsShape.size(),
                                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64,
                                                               &rawIdsTensor),
                          &err)
                || !rawIdsTensor) {
                return {false, {}, err, int(timer.elapsed()), {}};
            }
            OrtHandle<OrtValue> idsTensor(api->ReleaseValue, rawIdsTensor);

            const OrtValue* decInputs[] = {idsTensor.get(), encoderHidden.get()};
            OrtValue* rawLogits = nullptr;
            if (!ortCheck(api,
                          api->Run(m_impl->decoderSession.get(),
                                   nullptr,
                                   decInputNames,
                                   decInputs,
                                   2,
                                   decOutputNames,
                                   1,
                                   &rawLogits),
                          &err)
                || !rawLogits) {
                return {false, {}, err, int(timer.elapsed()), {}};
            }
            OrtHandle<OrtValue> logitsTensor(api->ReleaseValue, rawLogits);

            OrtTensorTypeAndShapeInfo* rawShapeInfo = nullptr;
            if (!ortCheck(api, api->GetTensorTypeAndShape(logitsTensor.get(), &rawShapeInfo), &err)
                || !rawShapeInfo) {
                return {false, {}, err, int(timer.elapsed()), {}};
            }
            OrtHandle<OrtTensorTypeAndShapeInfo> shapeInfo(api->ReleaseTensorTypeAndShapeInfo, rawShapeInfo);

            size_t dimCount = 0;
            if (!ortCheck(api, api->GetDimensionsCount(shapeInfo.get(), &dimCount), &err) || dimCount < 2) {
                return {false, {}, QStringLiteral("Forma de logits inválida del decoder."), int(timer.elapsed()), {}};
            }
            std::vector<int64_t> dims(dimCount, 0);
            if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), dims.data(), dimCount), &err))
                return {false, {}, err, int(timer.elapsed()), {}};

            const int64_t outSeqLen = dims[dimCount - 2];
            const int64_t vocabSize = dims[dimCount - 1];
            if (outSeqLen <= 0 || vocabSize <= 0)
                return {false, {}, QStringLiteral("Dimensiones vacías en logits del decoder."), int(timer.elapsed()), {}};

            void* rawData = nullptr;
            if (!ortCheck(api, api->GetTensorMutableData(logitsTensor.get(), &rawData), &err) || !rawData)
                return {false, {}, err, int(timer.elapsed()), {}};

            const float* logits = static_cast<const float*>(rawData)
                                + size_t(outSeqLen - 1) * size_t(vocabSize);
            int64_t bestId = m_impl->eosTokenId;
            float bestVal = -std::numeric_limits<float>::infinity();
            for (int64_t v = 0; v < vocabSize; ++v) {
                if (step == 0 && (v == m_impl->eosTokenId || v == m_impl->padTokenId))
                    continue;
                const float val = logits[v];
                if (std::isfinite(val) && val > bestVal) {
                    bestVal = val;
                    bestId = v;
                }
            }
            if (!std::isfinite(bestVal))
                break;
            tokens.append(bestId);
            if (bestId == m_impl->eosTokenId || bestId == m_impl->padTokenId)
                break;
        }

        const QString cleaned = cleanRecognizedLatex(m_impl->tokenizer.decode(tokens, true));
        if (cleaned.isEmpty())
            return {false, {}, QStringLiteral("No se pudo extraer ninguna fórmula válida."), int(timer.elapsed()), {}};
        return {true, cleaned, {}, int(timer.elapsed()), {cleaned}};
    }

    // Beam Search adaptativo (1..kBeamWidth): mantiene batch=1 en tokens claros y
    // solo ramifica a 2 beams cuando el margen top-1 vs top-2 es ambiguo.
    struct BeamState {
        QVector<int64_t> tokens;
        double logProbSum = 0.0;
    };
    auto normalizedScore = [](const BeamState& b) -> double {
        const int genLen = std::max(1, int(b.tokens.size()) - 1);
        return b.logProbSum / std::pow((5.0 + double(genLen)) / 6.0, kLengthPenaltyAlpha);
    };

    QVector<BeamState> activeBeams;
    activeBeams.append(BeamState{{m_impl->decoderStartTokenId}, 0.0});
    QVector<BeamState> finishedBeams;

    std::vector<float>& stepLogits = m_impl->stepLogitsBuf;
    int firstEosStep = -1;

    for (int step = 0; step < stepLimit; ++step) {
        if (activeBeams.isEmpty())
            break;
        if (firstEosStep >= 0 && step >= firstEosStep + kMaxExtraStepsAfterFirstEos)
            break;

        QVector<QVector<int64_t>> batchSeqs;
        batchSeqs.reserve(activeBeams.size());
        for (const BeamState& b : activeBeams)
            batchSeqs.append(b.tokens);

        int64_t vocabSize = 0;
        if (!runDecoderStep(batchSeqs, stepLogits, vocabSize, &err))
            return {false, {}, err, int(timer.elapsed()), {}};

        const int topKPerBeam = int(std::min<int64_t>(vocabSize, maxBeams * 2));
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

            const float cutoff = maxLogit - kLogitExpCutoff;
            double sumExp = 0.0;
            // Selección de top-K tokens y suma exponencial en un solo recorrido acotado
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
                && (topToks[0].logit - topToks[1].logit) < kAdaptiveBeamSplitMargin) {
                stepIsAmbiguous = true;
            }

            const int emitCount = stepIsAmbiguous ? int(topToks.size()) : 1;
            int emitted = 0;
            for (const TokScore& ts : topToks) {
                if (step == 0 && (ts.id == m_impl->eosTokenId || ts.id == m_impl->padTokenId))
                    continue;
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

        const int targetActiveCap = stepIsAmbiguous ? maxBeams : 1;
        QVector<BeamState> nextActive;
        nextActive.reserve(targetActiveCap);
        const int considerLimit = std::min(int(expanded.size()), maxBeams * 2);
        for (int i = 0; i < considerLimit; ++i) {
            const BeamState& cand = expanded[i];
            const int64_t lastTok = cand.tokens.back();
            if (lastTok == m_impl->eosTokenId || lastTok == m_impl->padTokenId) {
                if (i < maxBeams || finishedBeams.size() < maxBeams) {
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
            if (finishedBeams.size() >= maxBeams) {
                const double worstFinishedRaw = finishedBeams[maxBeams - 1].logProbSum;
                if (activeBeams.front().logProbSum < worstFinishedRaw - 1.0)
                    break;
            } else if (activeBeams.front().logProbSum < finishedBeams.front().logProbSum - 1.5) {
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

    struct ScoredCand {
        QString latex;
        double score = -1e9;
    };

    QVector<ScoredCand> rawBeamCandidates;
    QSet<QString> seenBeamKeys;
    rawBeamCandidates.reserve(finishedBeams.size());
    for (const BeamState& beam : finishedBeams) {
        const QString cleaned = cleanRecognizedLatex(m_impl->tokenizer.decode(beam.tokens, true));
        if (cleaned.isEmpty())
            continue;
        const QString key = math_ocr_detail::visualDedupKey(cleaned);
        if (!seenBeamKeys.contains(key)) {
            seenBeamKeys.insert(key);
            rawBeamCandidates.append(ScoredCand{cleaned, normalizedScore(beam)});
        }
    }

    if (rawBeamCandidates.isEmpty()) {
        return {false, {}, QStringLiteral("No se pudo extraer ninguna fórmula válida."), int(timer.elapsed()), {}};
    }

    // Validar contra MicroTeX: promover el primer candidato válido si el top-1 fallase el parser
    QVector<ScoredCand> validBeamCandidates;
    QVector<ScoredCand> invalidBeamCandidates;
    for (const ScoredCand& cand : rawBeamCandidates) {
        if (validateLatexFormula(cand.latex))
            validBeamCandidates.append(cand);
        else
            invalidBeamCandidates.append(cand);
    }

    QVector<ScoredCand> preferredScored = validBeamCandidates.isEmpty() ? invalidBeamCandidates : validBeamCandidates;

    // Promoción suave basada en correcciones previas del usuario:
    // si una alternativa real del beam está muy cerca en score del top-1 (`<= 1.25`) y el usuario
    // ha corregido ese par confusable al menos 2 veces (p. ej. `\alpha -> a`), se promueve a top-1
    // dejando el original inmediatamente disponible como candidato #2 en la barra.
    if (preferredScored.size() >= 2) {
        const QString& topLatex = preferredScored.front().latex;
        const double topScore = preferredScored.front().score;
        int bestPromoteIdx = -1;
        int bestBias = 1;
        for (int i = 1; i < preferredScored.size(); ++i) {
            if (topScore - preferredScored[i].score > 1.25)
                continue;
            const int bias = math_ocr_detail::userPreferenceScoreForTransition(topLatex, preferredScored[i].latex);
            if (bias > bestBias) {
                bestBias = bias;
                bestPromoteIdx = i;
            }
        }
        if (bestPromoteIdx > 0) {
            const ScoredCand promoted = preferredScored.takeAt(bestPromoteIdx);
            preferredScored.prepend(promoted);
        }
    }

    QStringList preferredBeam;
    preferredBeam.reserve(preferredScored.size());
    for (const ScoredCand& sc : preferredScored)
        preferredBeam.append(sc.latex);

    const QString primaryLatex = preferredBeam.front();
    QStringList candidates = buildConfusableAlternatives(primaryLatex, preferredBeam);

    // Si el usuario corrigió reiteradamente un par griego↔griego (p. ej. `\theta -> \phi` >= 2 veces)
    // y el modelo no tenía confianza abrumadora en top-1, promover esa alternativa a top-1.
    if (candidates.size() >= 2 && !preferredScored.isEmpty()) {
        const int genLen = std::max(1, int(finishedBeams.front().tokens.size()) - 1);
        const double avgLogProb = finishedBeams.front().logProbSum / double(genLen);
        if (avgLogProb < -0.15) {
            for (int i = 1; i < candidates.size(); ++i) {
                if (math_ocr_detail::userPreferenceScoreForTransition(candidates[0], candidates[i]) >= 2
                    && validateLatexFormula(candidates[i])) {
                    const QString promoted = candidates.takeAt(i);
                    candidates.prepend(promoted);
                    break;
                }
            }
        }
    }

    // Filtrar alternativas sintéticas que no validen en MicroTeX (manteniendo siempre candidates[0])
    if (candidates.size() > 1) {
        QStringList filtered;
        filtered.append(candidates.front());
        for (int i = 1; i < candidates.size(); ++i) {
            if (validateLatexFormula(candidates[i]))
                filtered.append(candidates[i]);
        }
        candidates = std::move(filtered);
    }

    return {true, candidates.front(), {}, int(timer.elapsed()), candidates};
}

MathOcrResult MathOcrEngine::recognizeStrokesFast(const QVector<Stroke>& strokes,
                                                  const QSet<QString>& selectedIds) {
    const QImage img = imageForModel(strokes, selectedIds);
    if (img.isNull())
        return {false, {}, QStringLiteral("No hay trazos de tinta seleccionados para reconocer."), 0, {}};
    return recognizeImageInternal(img, true);
}

MathOcrResult MathOcrEngine::recognizeStrokes(const QVector<Stroke>& strokes,
                                              const QSet<QString>& selectedIds) {
    QElapsedTimer totalTimer;
    totalTimer.start();

    QVector<QVector<QSet<QString>>> segmented = segmentStrokesForLargeMath(strokes, selectedIds);
    if (segmented.isEmpty())
        return {false, {}, QStringLiteral("No hay trazos de tinta seleccionados para reconocer."), 0, {}};

    // Con el renglón entero hay contexto: partirlo solo conviene al modelo antiguo.
    loadModel();
    if (m_impl->readsWholeLines) {
        for (QVector<QSet<QString>>& line : segmented) {
            QSet<QString> whole;
            for (const QSet<QString>& chunk : std::as_const(line))
                whole.unite(chunk);
            line = {whole};
        }
    }

    // Caso normal (1 renglón, 1 bloque): camino directo sin sobrecosto
    if (segmented.size() == 1 && segmented[0].size() == 1) {
        const QImage img = imageForModel(strokes, selectedIds);
        if (img.isNull())
            return {false, {}, QStringLiteral("No hay trazos de tinta seleccionados para reconocer."), 0, {}};
        return recognizeImageInternal(img, false);
    }

    // Selección grande (múltiples renglones o ecuación muy ancha): reconocer cada bloque
    // a resolución completa (384x384) en modo rápido y ensamblar el LaTeX final.
    QStringList recognizedLines;
    QString lastErr;
    for (const QVector<QSet<QString>>& lineChunks : segmented) {
        QStringList chunkParts;
        for (const QSet<QString>& chunkIds : lineChunks) {
            const QImage chunkImg = imageForModel(strokes, chunkIds);
            if (chunkImg.isNull())
                continue;
            const MathOcrResult chunkRes = recognizeImageInternal(chunkImg, true);
            if (chunkRes.ok && !chunkRes.latex.trimmed().isEmpty())
                chunkParts.append(chunkRes.latex.trimmed());
            else if (lastErr.isEmpty() && !chunkRes.error.isEmpty())
                lastErr = chunkRes.error;
        }
        const QString joinedLine = cleanRecognizedLatex(chunkParts.join(QLatin1Char(' ')));
        if (!joinedLine.isEmpty())
            recognizedLines.append(joinedLine);
    }

    if (recognizedLines.isEmpty()) {
        // Fallback al reconocimiento de imagen completa si falló el segmentado
        const QImage img = imageForModel(strokes, selectedIds);
        if (!img.isNull())
            return recognizeImageInternal(img, false);
        return {false, {}, lastErr.isEmpty() ? QStringLiteral("No se pudo extraer ninguna fórmula válida.") : lastErr,
                int(totalTimer.elapsed()), {}};
    }

    QString combined;
    const bool hasNestedEnv = std::any_of(recognizedLines.cbegin(), recognizedLines.cend(), [](const QString& l) {
        return l.contains(QLatin1String("\\begin{aligned}")) || l.contains(QLatin1String("\\begin{cases}"));
    });
    if (recognizedLines.size() == 1 || hasNestedEnv) {
        combined = recognizedLines.join(QStringLiteral(" \\\\ "));
    } else {
        combined = QStringLiteral("\\begin{aligned} ")
                   + recognizedLines.join(QStringLiteral(" \\\\ "))
                   + QStringLiteral(" \\end{aligned}");
    }

    if (!validateLatexFormula(combined)) {
        // Si el ensamblado multi-bloque no valida en MicroTeX, intentar la imagen completa.
        const QImage img = imageForModel(strokes, selectedIds);
        if (!img.isNull()) {
            const MathOcrResult fullRes = recognizeImageInternal(img, false);
            if (fullRes.ok)
                return fullRes;
        }
    }

    QStringList candidates = buildConfusableAlternatives(combined, {combined});
    if (candidates.isEmpty())
        candidates.append(combined);
    return {true, candidates.front(), {}, int(totalTimer.elapsed()), candidates};
}

} // namespace finily
