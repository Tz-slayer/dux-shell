#include "spine_runtime.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>

#include <dlfcn.h>
#include <mutex>

namespace {

struct RuntimeSlot {
    void *dlHandle = nullptr;
    const DuxSpineApi *api = nullptr;
    QString loadError;
};

QString pluginDirectory()
{
#ifdef DUX_SPINE_PLUGIN_DIR
    return QStringLiteral(DUX_SPINE_PLUGIN_DIR);
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void *>(&pluginDirectory), &info) && info.dli_fname)
        return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
    return QCoreApplication::applicationDirPath();
#endif
}

const RuntimeSlot &loadRuntimeSlot(int minorVersion)
{
    static std::mutex mutex;
    static RuntimeSlot rt42;
    static RuntimeSlot rt43;

    std::lock_guard<std::mutex> lock(mutex);
    RuntimeSlot &slot = (minorVersion == 3) ? rt43 : rt42;
    if (slot.api || !slot.loadError.isEmpty())
        return slot;

    const QString libName = (minorVersion == 3) ? QStringLiteral("libdux_spine_rt43.so")
                                                : QStringLiteral("libdux_spine_rt42.so");
    const QString dir = pluginDirectory();
    const QString candidate = QDir(dir).filePath(libName);
    const QByteArray pathBytes = QFileInfo::exists(candidate) ? candidate.toUtf8() : libName.toUtf8();

    slot.dlHandle = dlopen(pathBytes.constData(), RTLD_NOW | RTLD_LOCAL);
    if (!slot.dlHandle) {
        const char *err = dlerror();
        slot.loadError = QStringLiteral("failed to load %1: %2")
                             .arg(libName, QString::fromUtf8(err ? err : "unknown dlopen error"));
        return slot;
    }

    auto fn = reinterpret_cast<DuxSpineGetApiFn>(dlsym(slot.dlHandle, "dux_spine_runtime_api_v1"));
    if (!fn) {
        slot.loadError = QStringLiteral("missing dux_spine_runtime_api_v1 in %1").arg(libName);
        dlclose(slot.dlHandle);
        slot.dlHandle = nullptr;
        return slot;
    }

    const DuxSpineApi *api = fn();
    if (!api || api->structSize != sizeof(DuxSpineApi)) {
        slot.loadError = QStringLiteral("incompatible ABI in %1").arg(libName);
        dlclose(slot.dlHandle);
        slot.dlHandle = nullptr;
        return slot;
    }

    slot.api = api;
    return slot;
}

int selectRuntimeMinor(const QString &spineVersion)
{
    if (spineVersion.startsWith(QStringLiteral("4.3")))
        return 3;
    return 2;
}

} // namespace

SpineInstance::~SpineInstance()
{
    unload();
}

void SpineInstance::unload()
{
    if (m_api && m_handle)
        m_api->destroy(m_handle);
    m_handle = nullptr;
    m_api = nullptr;
    m_sourceVersion.clear();
    m_pages.clear();
    m_skins.clear();
    m_animations.clear();
    m_animDurations.clear();
}

bool SpineInstance::load(const QString &jsonPath, const QString &atlasPath, QString *errorOut)
{
    unload();

    QFile jsonFile(jsonPath);
    if (!jsonFile.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("cannot open skeleton json: %1").arg(jsonPath);
        return false;
    }
    const QByteArray jsonBytes = jsonFile.readAll();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut) *errorOut = QStringLiteral("invalid skeleton json: %1").arg(parseError.errorString());
        return false;
    }

    m_sourceVersion = doc.object().value(QStringLiteral("skeleton")).toObject().value(QStringLiteral("spine")).toString();
    const int minor = selectRuntimeMinor(m_sourceVersion);
    const RuntimeSlot &rt = loadRuntimeSlot(minor);
    if (!rt.api) {
        if (errorOut) *errorOut = rt.loadError;
        return false;
    }

    const QByteArray atlasUtf8 = QFileInfo(atlasPath).absoluteFilePath().toUtf8();
    char errBuf[512] = {};
    DuxSpineHandle *handle = rt.api->create(
        jsonBytes.constData(),
        static_cast<uint32_t>(jsonBytes.size()),
        atlasUtf8.constData(),
        errBuf,
        sizeof(errBuf));
    if (!handle) {
        if (errorOut) *errorOut = QString::fromUtf8(errBuf);
        return false;
    }

    m_api = rt.api;
    m_handle = handle;

    const int32_t nPages = m_api->pageCount(m_handle);
    m_pages.reserve(nPages);
    for (int32_t i = 0; i < nPages; ++i) {
        DuxSpinePageInfo info{};
        if (m_api->pageInfo(m_handle, i, &info)) {
            m_pages.push_back(Page{
                QString::fromUtf8(info.path),
                info.width,
                info.height,
                info.pma != 0,
                info.mipmap != 0,
            });
        }
    }

    const int32_t nSkins = m_api->skinCount(m_handle);
    m_skins.reserve(nSkins);
    for (int32_t i = 0; i < nSkins; ++i)
        m_skins.push_back(QString::fromUtf8(m_api->skinName(m_handle, i)));

    const int32_t nAnims = m_api->animationCount(m_handle);
    m_animations.reserve(nAnims);
    m_animDurations.reserve(nAnims);
    for (int32_t i = 0; i < nAnims; ++i) {
        float dur = 0.0f;
        m_animations.push_back(QString::fromUtf8(m_api->animationName(m_handle, i, &dur)));
        m_animDurations.push_back(dur);
    }

    return true;
}

float SpineInstance::animationDuration(const QString &name) const
{
    const int idx = m_animations.indexOf(name);
    return idx >= 0 ? m_animDurations[idx] : 0.0f;
}

bool SpineInstance::setSkins(const QStringList &skins, QString *errorOut)
{
    if (!m_api || !m_handle) {
        if (errorOut) *errorOut = QStringLiteral("spine instance not loaded");
        return false;
    }
    QVector<QByteArray> encoded;
    QVector<const char *> ptrs;
    encoded.reserve(skins.size());
    ptrs.reserve(skins.size());
    for (const QString &s : skins) {
        if (s.isEmpty())
            continue;
        encoded.push_back(s.toUtf8());
        ptrs.push_back(encoded.back().constData());
    }
    char errBuf[512] = {};
    if (!m_api->setSkins(m_handle, ptrs.data(), static_cast<int32_t>(ptrs.size()), errBuf, sizeof(errBuf))) {
        if (errorOut) *errorOut = QString::fromUtf8(errBuf);
        return false;
    }
    return true;
}

bool SpineInstance::setAnimation(int trackIndex, const QString &animation, bool loop, QString *errorOut)
{
    if (!m_api || !m_handle) {
        if (errorOut) *errorOut = QStringLiteral("spine instance not loaded");
        return false;
    }
    const QByteArray animUtf8 = animation.toUtf8();
    char errBuf[512] = {};
    if (!m_api->setAnimation(m_handle, trackIndex, animUtf8.constData(), loop ? 1 : 0, errBuf, sizeof(errBuf))) {
        if (errorOut) *errorOut = QString::fromUtf8(errBuf);
        return false;
    }
    return true;
}

void SpineInstance::resetPose()
{
    if (m_api && m_handle)
        m_api->resetPose(m_handle);
}

void SpineInstance::advance(float deltaSeconds)
{
    if (m_api && m_handle)
        m_api->advance(m_handle, deltaSeconds);
}

bool SpineInstance::render(DuxSpineFrame &outFrame)
{
    if (!m_api || !m_handle)
        return false;
    return m_api->render(m_handle, &outFrame) != 0;
}

bool SpineInstance::boneWorldPosition(const QString &boneName, QPointF *outPos) const
{
    if (!m_api || !m_handle)
        return false;
    const QByteArray encoded = boneName.toUtf8();
    float x = 0.0f, y = 0.0f;
    if (!m_api->boneWorldPosition(m_handle, encoded.constData(), &x, &y))
        return false;
    if (outPos) *outPos = QPointF(x, y);
    return true;
}

bool SpineInstance::slotWorldCenter(const QString &slotName, QPointF *outPos) const
{
    if (!m_api || !m_handle)
        return false;
    const QByteArray encoded = slotName.toUtf8();
    float x = 0.0f, y = 0.0f;
    if (!m_api->slotWorldCenter(m_handle, encoded.constData(), &x, &y))
        return false;
    if (outPos) *outPos = QPointF(x, y);
    return true;
}

void SpineInstance::setSlotTints(const QVector<SlotTint> &tints)
{
    if (!m_api || !m_handle || !m_api->setSlotTints)
        return;
    if (tints.isEmpty()) {
        m_api->setSlotTints(m_handle, nullptr, 0);
        return;
    }
    QVector<QByteArray> names;
    QVector<DuxSpineSlotTint> raw;
    names.reserve(tints.size());
    raw.reserve(tints.size());
    for (const SlotTint &t : tints) {
        if (t.slotName.isEmpty())
            continue;
        names.push_back(t.slotName.toUtf8());
        raw.push_back(DuxSpineSlotTint{
            names.back().constData(),
            t.r, t.g, t.b, t.a,
            t.glowR, t.glowG, t.glowB,
        });
    }
    m_api->setSlotTints(m_handle, raw.constData(), static_cast<int32_t>(raw.size()));
}
