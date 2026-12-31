#include "CachedFormulaDecoder.h"

#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace finily {
namespace {

// Más allá de esta distancia la segunda opción no es una duda real.
constexpr float kDoubtMargin = 4.0f;

} // namespace

bool CachedFormulaDecoder::configure(const QVector<QByteArray>& inputs, const QVector<QByteArray>& outputs,
                                     int64_t heads, int64_t headSize) {
    clear();
    if (heads <= 0 || headSize <= 0 || !inputs.contains("use_cache_branch"))
        return false;
    QVector<QByteArray> past;
    QVector<QByteArray> present;
    for (const QByteArray& name : inputs) {
        if (!name.startsWith("past_key_values."))
            continue;
        const QByteArray output = "present." + name.mid(int(qstrlen("past_key_values.")));
        if (!outputs.contains(output))
            return false;
        past.append(name);
        present.append(output);
    }
    m_pastNames = past;
    m_presentNames = present;
    m_heads = heads;
    m_headSize = headSize;
    return isActive();
}

bool CachedFormulaDecoder::complete(const Request& request, QVector<int64_t>& tokens,
                                    QVector<Doubt>* doubts, QString* errorOut) const {
    const OrtApi* api = request.api;
    const size_t cacheCount = size_t(m_pastNames.size());

    std::vector<const char*> inputNames = {"input_ids", "encoder_hidden_states", "use_cache_branch"};
    std::vector<const char*> outputNames = {"logits"};
    for (size_t i = 0; i < cacheCount; ++i) {
        inputNames.push_back(m_pastNames[qsizetype(i)].constData());
        outputNames.push_back(m_presentNames[qsizetype(i)].constData());
    }

    const auto tensor = [&](void* data, size_t bytes, const auto& shape, ONNXTensorElementDataType type,
                            OrtHandle<OrtValue>& out) {
        OrtValue* raw = nullptr;
        if (!ortCheck(api, api->CreateTensorWithDataAsOrtValue(request.memory, data, bytes, shape.data(),
                                                               shape.size(), type, &raw), errorOut) || !raw) {
            return false;
        }
        out = OrtHandle<OrtValue>(api->ReleaseValue, raw);
        return true;
    };

    float nothing = 0.0f;
    const std::array<int64_t, 4> emptyShape = {1, m_heads, 0, m_headSize};
    std::vector<OrtHandle<OrtValue>> cache(cacheCount);
    for (auto& value : cache) {
        if (!tensor(&nothing, 0, emptyShape, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, value))
            return false;
    }

    for (bool first = true; tokens.size() <= request.maxTokens; first = false) {
        int64_t* fed = first ? tokens.data() : &tokens.last();
        const std::array<int64_t, 2> idsShape = {1, first ? int64_t(tokens.size()) : 1};
        const std::array<int64_t, 1> flagShape = {1};
        bool useCache = !first;
        OrtHandle<OrtValue> ids;
        OrtHandle<OrtValue> flag;
        if (!tensor(fed, size_t(idsShape[1]) * sizeof(int64_t), idsShape, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, ids)
            || !tensor(&useCache, sizeof(bool), flagShape, ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL, flag)) {
            return false;
        }

        std::vector<const OrtValue*> inputs = {ids.get(), request.encoded, flag.get()};
        for (const auto& value : cache)
            inputs.push_back(value.get());
        std::vector<OrtValue*> raw(cacheCount + 1, nullptr);
        const bool ran = ortCheck(api, api->Run(request.session, nullptr, inputNames.data(), inputs.data(),
                                                inputs.size(), outputNames.data(), outputNames.size(), raw.data()),
                                  errorOut);
        std::vector<OrtHandle<OrtValue>> outputs;
        outputs.reserve(raw.size());
        for (OrtValue* value : raw)
            outputs.emplace_back(api->ReleaseValue, value);
        if (!ran || !outputs.front())
            return false;

        for (size_t i = 0; i < cacheCount; ++i) {
            // Lo que se ve en la imagen no cambia: solo se guarda la primera vez.
            if (first || m_pastNames[qsizetype(i)].contains(".decoder."))
                cache[i] = std::move(outputs[i + 1]);
        }

        OrtTensorTypeAndShapeInfo* rawInfo = nullptr;
        if (!ortCheck(api, api->GetTensorTypeAndShape(outputs.front().get(), &rawInfo), errorOut) || !rawInfo)
            return false;
        OrtHandle<OrtTensorTypeAndShapeInfo> info(api->ReleaseTensorTypeAndShapeInfo, rawInfo);
        std::array<int64_t, 3> shape{};
        void* data = nullptr;
        if (!ortCheck(api, api->GetDimensions(info.get(), shape.data(), shape.size()), errorOut)
            || !ortCheck(api, api->GetTensorMutableData(outputs.front().get(), &data), errorOut)
            || !data || shape[1] <= 0 || shape[2] <= 1) {
            return false;
        }

        const float* scores = static_cast<const float*>(data) + size_t(shape[1] - 1) * size_t(shape[2]);
        const int64_t vocabLimit = (request.maxValidToken > 0)
            ? std::min(shape[2], request.maxValidToken)
            : shape[2];
        const bool isFirstGenerated = (tokens.size() == 1);
        int64_t best = request.endToken;
        int64_t second = request.endToken;
        float bestScore = -std::numeric_limits<float>::infinity();
        float secondScore = bestScore;
        for (int64_t token = 0; token < vocabLimit; ++token) {
            if (isFirstGenerated && (token == request.endToken || token == request.padToken))
                continue;
            if (scores[token] > bestScore) {
                second = best;
                secondScore = bestScore;
                best = token;
                bestScore = scores[token];
            } else if (scores[token] > secondScore) {
                second = token;
                secondScore = scores[token];
            }
        }
        if (doubts && bestScore - secondScore < kDoubtMargin && second != request.endToken)
            doubts->append({tokens.size(), second, bestScore - secondScore});
        if (best == request.endToken || (request.padToken >= 0 && best == request.padToken))
            break;
        tokens.append(best);
        // Guardia contra bucles de repetición.
        const qsizetype nTok = tokens.size();
        if (nTok >= 13) {
            bool same = true;
            for (qsizetype k = 2; k <= 12; ++k) {
                if (tokens[nTok - k] != tokens[nTok - 1]) { same = false; break; }
            }
            if (same)
                break;
        }
        if (nTok >= 17) {
            bool cycle = true;
            for (qsizetype k = 1; k <= 8; ++k) {
                if (tokens[nTok - k] != tokens[nTok - 8 - k]) { cycle = false; break; }
            }
            if (cycle)
                break;
        }
    }
    return true;
}

bool CachedFormulaDecoder::read(const Request& request, QVector<QVector<int64_t>>& readings,
                                QString* errorOut) const {
    readings.clear();
    QVector<int64_t> main = {request.startToken};
    QVector<Doubt> doubts;
    if (!complete(request, main, request.alternatives > 0 ? &doubts : nullptr, errorOut))
        return false;
    readings.append(main);

    std::sort(doubts.begin(), doubts.end(), [](const Doubt& a, const Doubt& b) { return a.margin < b.margin; });
    for (qsizetype i = 0; i < std::min<qsizetype>(doubts.size(), request.alternatives); ++i) {
        QVector<int64_t> other = main.first(doubts[i].at);
        other.append(doubts[i].second);
        if (!complete(request, other, nullptr, nullptr))
            break; // las alternativas son un extra: la lectura principal ya vale
        readings.append(other);
    }
    return true;
}

} // namespace finily
