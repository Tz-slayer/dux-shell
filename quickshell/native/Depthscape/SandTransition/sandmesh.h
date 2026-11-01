#pragma once

#include <QSize>
#include <private/qquickshadereffectmesh_p.h>

class SandMesh : public QQuickShaderEffectMesh
{
    Q_OBJECT
    Q_PROPERTY(QSize grid READ grid WRITE setGrid NOTIFY gridChanged)

public:
    explicit SandMesh(QObject *parent = nullptr);

    QSize grid() const { return m_grid; }
    void setGrid(const QSize &value);

    bool validateAttributes(const QList<QByteArray> &attributes, int *posIndex) override;
    QSGGeometry *updateGeometry(QSGGeometry *geometry, int attrCount, int posIndex,
                                const QRectF &srcRect, const QRectF &rect) override;
    QString log() const override { return {}; }

signals:
    void gridChanged();

private:
    QSize m_grid = QSize(480, 270);
};
