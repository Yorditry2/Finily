#pragma once

#include "OnnxRuntimeLoader.h"

#include <QByteArray>
#include <QVector>

#include <cstdint>

namespace finily {

// Decodificador con memoria de atención (TexTeller): en cada paso solo procesa el símbolo nuevo.
class CachedFormulaDecoder {
public:
    // Devuelve false si el modelo no guarda memoria (formato antiguo, pix2text).
    bool configure(const QVector<QByteArray>& inputs, const QVector<QByteArray>& outputs,
                   int64_t heads, int64_t headSize);
    bool isActive() const { return !m_pastNames.isEmpty(); }
    void clear() { *this = {}; }

    struct Request {
        const OrtApi* api = nullptr;
        OrtMemoryInfo* memory = nullptr;
        OrtSession* session = nullptr;
        const OrtValue* encoded = nullptr;
        int64_t startToken = 0;
        int64_t endToken = 2;
        int64_t padToken = -1;
        int64_t maxValidToken = -1;
        int maxTokens = 256;
        int alternatives = 0; // lecturas extra, cambiando los símbolos más dudosos
    };
    // La primera lectura es la mejor.
    bool read(const Request& request, QVector<QVector<int64_t>>& readings, QString* errorOut) const;

private:
    struct Doubt {
        qsizetype at = 0;       // posición del símbolo dentro de la lectura
        int64_t second = 0;     // el siguiente más probable
        float margin = 0.0f;    // cuánto le faltó para ganar
    };
    bool complete(const Request& request, QVector<int64_t>& tokens, QVector<Doubt>* doubts,
                  QString* errorOut) const;

    QVector<QByteArray> m_pastNames;    // entradas past_key_values.*
    QVector<QByteArray> m_presentNames; // salidas present.*, en el mismo orden
    int64_t m_heads = 0;
    int64_t m_headSize = 0;
};

} // namespace finily
