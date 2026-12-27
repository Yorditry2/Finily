# Paquete Android (APK). Solo se incluye al compilar con el kit de Qt para Android.
set_target_properties(finily PROPERTIES
    QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android/package"
    QT_ANDROID_PACKAGE_NAME "app.finily.pizarra"
    QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}"
    # Android 11: desde ahí se puede escribir en Documentos y Descargas sin pedir permisos.
    QT_ANDROID_MIN_SDK_VERSION 30
    # Con 36, Android ignora en tabletas la orientación horizontal que pide la app.
    QT_ANDROID_TARGET_SDK_VERSION 35
)
math(EXPR FINILY_ANDROID_CODE
     "${PROJECT_VERSION_MAJOR} * 10000 + ${PROJECT_VERSION_MINOR} * 100 + ${PROJECT_VERSION_PATCH}")
set_target_properties(finily PROPERTIES QT_ANDROID_VERSION_CODE ${FINILY_ANDROID_CODE})
# Conexiones seguras (buscar y bajar versiones nuevas): build-apk.sh deja aquí OpenSSL.
if(FINILY_OPENSSL_DIR)
    set_target_properties(finily PROPERTIES QT_ANDROID_EXTRA_LIBS
        "${FINILY_OPENSSL_DIR}/${ANDROID_ABI}/libcrypto_3.so;${FINILY_OPENSSL_DIR}/${ANDROID_ABI}/libssl_3.so")
endif()
qt_finalize_executable(finily)
