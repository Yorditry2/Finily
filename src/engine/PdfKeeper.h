#pragma once

#include <QString>

namespace finily {

// Los cuadernos apuntan al PDF original. Para que no se queden sin él si se mueve, se renombra o se
// borra, Finily guarda otro enlace al mismo archivo (no ocupa más; solo se copia si está en otro disco).

// Protege el PDF en segundo plano; una vez por archivo y sesión.
void keepPdf(const QString& path);
// Dónde está guardado un PDF que ya no aparece en su sitio; vacío si no se llegó a guardar.
QString keptPdf(const QString& path);
// Espera a que terminen los que estén en marcha.
void waitForKeptPdfs();

} // namespace finily
