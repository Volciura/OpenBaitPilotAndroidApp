#pragma once
#include <QtGlobal>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif
inline bool bindBridgeWifi(qintptr descriptor) {
#ifdef Q_OS_ANDROID
    return QJniObject::callStaticMethod<jboolean>(
        "org/kogger/koggerapp/BridgeWifi", "bind", "(I)Z", jint(descriptor));
#else
    Q_UNUSED(descriptor);
    return true;
#endif
}
