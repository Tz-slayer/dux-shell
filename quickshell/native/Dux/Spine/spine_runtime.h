#pragma once

#include "spine_abi.h"

#include <QByteArray>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

class SpineRuntimeLibrary;

class SpineInstance {
public:
    struct SlotTint {
        QString slotName;
        float r = 1.0f;
        float g = 1.0f;
        float b = 1.0f;
        float a = 1.0f;
        float glowR = 0.0f;
        float glowG = 0.0f;
        float glowB = 0.0f;
    };

    struct Page {
        QString path;
        int width = 0;
        int height = 0;
        bool pma = false;
        bool mipmap = false;
    };

    SpineInstance() = default;
    ~SpineInstance();

    SpineInstance(const SpineInstance &) = delete;
    SpineInstance &operator=(const SpineInstance &) = delete;

    bool load(const QString &jsonPath, const QString &atlasPath, QString *errorOut = nullptr);
    void unload();

    bool isValid() const { return m_handle != nullptr; }
    int runtimeMajor() const { return m_api ? m_api->runtimeMajor : 0; }
    int runtimeMinor() const { return m_api ? m_api->runtimeMinor : 0; }
    QString sourceVersion() const { return m_sourceVersion; }

    const QVector<Page> &pages() const { return m_pages; }
    const QStringList &skins() const { return m_skins; }
    const QStringList &animations() const { return m_animations; }
    float animationDuration(const QString &name) const;

    bool setSkins(const QStringList &skins, QString *errorOut = nullptr);
    bool setAnimation(int trackIndex, const QString &animation, bool loop, QString *errorOut = nullptr);
    void resetPose();
    void advance(float deltaSeconds);
    bool render(DuxSpineFrame &outFrame);

    bool boneWorldPosition(const QString &boneName, QPointF *outPos) const;
    bool slotWorldCenter(const QString &slotName, QPointF *outPos) const;
    void setSlotTints(const QVector<SlotTint> &tints);

private:
    const DuxSpineApi *m_api = nullptr;
    DuxSpineHandle *m_handle = nullptr;
    QString m_sourceVersion;
    QVector<Page> m_pages;
    QStringList m_skins;
    QStringList m_animations;
    QVector<float> m_animDurations;
};
