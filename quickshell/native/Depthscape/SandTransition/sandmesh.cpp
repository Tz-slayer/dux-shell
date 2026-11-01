#include "sandmesh.h"

#include <QSGGeometry>

SandMesh::SandMesh(QObject *parent)
    : QQuickShaderEffectMesh(parent)
{
}

void SandMesh::setGrid(const QSize &value)
{
    const QSize clamped(qBound(1, value.width(), 1920), qBound(1, value.height(), 1080));
    if (clamped == m_grid)
        return;
    m_grid = clamped;
    emit gridChanged();
    emit geometryChanged();
}

bool SandMesh::validateAttributes(const QList<QByteArray> &attributes, int *posIndex)
{
    if (attributes.size() != 2 || !attributes.contains("qt_Vertex") || !attributes.contains("qt_MultiTexCoord0"))
        return false;
    if (posIndex)
        *posIndex = attributes.indexOf("qt_Vertex");
    return true;
}

QSGGeometry *SandMesh::updateGeometry(QSGGeometry *geometry, int attrCount, int posIndex,
                                      const QRectF &srcRect, const QRectF &rect)
{
    Q_UNUSED(srcRect);

    static constexpr int corners = 6;
    // Two overlapping particle roles per cell: the outgoing grain and the
    // incoming grain. The vertex shader selects the role from the particle id.
    const int cells = m_grid.width() * m_grid.height() * 2;
    const int vertexCount = cells * corners;

    if (!geometry) {
        geometry = new QSGGeometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), vertexCount);
        geometry->setDrawingMode(QSGGeometry::DrawTriangles);
        geometry->setVertexDataPattern(QSGGeometry::StaticPattern);
    } else if (geometry->vertexCount() != vertexCount) {
        geometry->allocate(vertexCount);
        geometry->setDrawingMode(QSGGeometry::DrawTriangles);
    }

    // attrCount is 2 and posIndex is 0 for ShaderEffect meshes; both attributes
    // come from the interleaved TexturedPoint2D layout.
    Q_UNUSED(attrCount);
    Q_UNUSED(posIndex);

    QSGGeometry::TexturedPoint2D *v = geometry->vertexDataAsTexturedPoint2D();
    const float cellW = float(rect.width()) / m_grid.width();
    const float cellH = float(rect.height()) / m_grid.height();
    const float halfW = cellW * 0.5f * 1.15f;
    const float halfH = cellH * 0.5f * 1.15f;
    static const float offX[corners] = {-1, 1, -1, -1, 1, 1};
    static const float offY[corners] = {-1, -1, 1, 1, -1, 1};

    int pid = 0;
    for (int gy = 0; gy < m_grid.height(); ++gy) {
        for (int gx = 0; gx < m_grid.width(); ++gx, ++pid) {
            const float homeX = float(rect.left()) + (gx + 0.5f) * cellW;
            const float homeY = float(rect.top()) + (gy + 0.5f) * cellH;
            for (int role = 0; role < 2; ++role) {
                const float particle = float(pid + role * m_grid.width() * m_grid.height());
                for (int c = 0; c < corners; ++c) {
                    v->x = homeX + offX[c] * halfW;
                    v->y = homeY + offY[c] * halfH;
                    v->tx = particle;
                    v->ty = float(c);
                    ++v;
                }
            }
        }
    }

    return geometry;
}
