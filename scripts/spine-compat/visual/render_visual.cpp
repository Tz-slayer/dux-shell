#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QRunnable>
#include <QUrl>
#include <QVulkanInstance>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

#include <iostream>
#include <memory>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);

    if (argc < 5) {
        std::cerr << "usage: render_visual <importDir> <packDir> <stage:kv_da|chars_board|full> <outPng> [seconds] [width] [height]\n";
        return 2;
    }

    const QString importDir = QString::fromLocal8Bit(argv[1]);
    const QString packDir = QString::fromLocal8Bit(argv[2]);
    const QString stage = QString::fromLocal8Bit(argv[3]);
    const QString outPng = QString::fromLocal8Bit(argv[4]);
    const double seconds = argc > 5 ? QString::fromLocal8Bit(argv[5]).toDouble() : 0.0;
    const int width = argc > 6 ? QString::fromLocal8Bit(argv[6]).toInt() : 1250;
    const int height = argc > 7 ? QString::fromLocal8Bit(argv[7]).toInt() : 540;

    QVulkanInstance vkInst;
    std::unique_ptr<QRhi> rhi;
    if (vkInst.create()) {
        QRhiVulkanInitParams vkParams;
        vkParams.inst = &vkInst;
        rhi.reset(QRhi::create(QRhi::Vulkan, &vkParams));
    }
    if (!rhi) {
        std::cerr << "failed to create headless Vulkan QRhi\n";
        return 1;
    }

    const QSize pixelSize(width, height);
    std::unique_ptr<QRhiTexture> colorTex(rhi->newTexture(
        QRhiTexture::RGBA8,
        pixelSize,
        1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    if (!colorTex->create()) {
        std::cerr << "failed to create offscreen color texture\n";
        return 1;
    }
    std::unique_ptr<QRhiRenderBuffer> ds(rhi->newRenderBuffer(
        QRhiRenderBuffer::DepthStencil, pixelSize, 1));
    if (!ds->create()) {
        std::cerr << "failed to create depth/stencil buffer\n";
        return 1;
    }
    QRhiTextureRenderTargetDescription rtDesc;
    rtDesc.setColorAttachments({QRhiColorAttachment(colorTex.get())});
    rtDesc.setDepthStencilBuffer(ds.get());
    std::unique_ptr<QRhiTextureRenderTarget> rt(rhi->newTextureRenderTarget(rtDesc));
    std::unique_ptr<QRhiRenderPassDescriptor> rp(rt->newCompatibleRenderPassDescriptor());
    rt->setRenderPassDescriptor(rp.get());
    if (!rt->create()) {
        std::cerr << "failed to create offscreen render target\n";
        return 1;
    }

    QQuickRenderControl renderControl;
    QQuickWindow window(&renderControl);
    window.setColor(Qt::black);
    window.setGeometry(0, 0, width, height);
    window.setGraphicsDevice(QQuickGraphicsDevice::fromRhi(rhi.get()));
    window.setRenderTarget(QQuickRenderTarget::fromRhiRenderTarget(rt.get()));

    if (!renderControl.initialize()) {
        std::cerr << "failed to initialize QQuickRenderControl\n";
        return 1;
    }

    QQmlEngine engine;
    engine.addImportPath(importDir);
    QQmlComponent component(&engine, QUrl::fromLocalFile(QStringLiteral(SOURCE_QML_PATH)));
    if (component.isError()) {
        for (const auto &err : component.errors())
            std::cerr << err.toString().toStdString() << '\n';
        return 1;
    }

    std::unique_ptr<QObject> rootObj(component.create());
    auto *rootItem = qobject_cast<QQuickItem *>(rootObj.get());
    if (!rootItem) {
        std::cerr << "failed to create root QQuickItem\n";
        return 1;
    }
    rootItem->setParentItem(window.contentItem());
    rootItem->setSize(QSizeF(width, height));

    QFile sceneFile(packDir + QStringLiteral("/scene/wallpaper-scene.json"));
    if (!sceneFile.open(QIODevice::ReadOnly)) {
        std::cerr << "cannot read scene file: " << sceneFile.fileName().toStdString() << '\n';
        return 1;
    }
    const QString sceneJsonText = QString::fromUtf8(sceneFile.readAll());

    QMetaObject::invokeMethod(rootItem, "loadStage",
                              Q_ARG(QVariant, sceneJsonText),
                              Q_ARG(QVariant, packDir),
                              Q_ARG(QVariant, stage),
                              Q_ARG(QVariant, seconds));
    if (!rootItem->property("ready").toBool()) {
        std::cerr << "scene error: " << rootItem->property("errorString").toString().toStdString() << '\n';
        return 1;
    }

    renderControl.polishItems();
    renderControl.beginFrame();
    renderControl.sync();
    renderControl.render();
    renderControl.endFrame();

    QRhiReadbackResult rb;
    bool rbDone = false;
    rb.completed = [&rbDone] { rbDone = true; };
    QRhiCommandBuffer *cb = nullptr;
    rhi->beginOffscreenFrame(&cb);
    QRhiResourceUpdateBatch *u = rhi->nextResourceUpdateBatch();
    u->readBackTexture(QRhiReadbackDescription(colorTex.get()), &rb);
    cb->resourceUpdate(u);
    rhi->endOffscreenFrame();

    if (!rbDone || rb.data.isEmpty()) {
        std::cerr << "texture readback failed\n";
        return 1;
    }

    QImage img(reinterpret_cast<const uchar *>(rb.data.constData()),
               rb.pixelSize.width(),
               rb.pixelSize.height(),
               QImage::Format_RGBA8888_Premultiplied);
    QImage outImg = img.convertToFormat(QImage::Format_RGBA8888);
    if (rhi->isYUpInFramebuffer())
        outImg = outImg.flipped(Qt::Vertical);
    if (!outImg.save(outPng)) {
        std::cerr << "failed to save PNG: " << outPng.toStdString() << '\n';
        return 1;
    }

    std::cout << "saved " << outPng.toStdString() << " (" << outImg.width() << "x" << outImg.height() << ")\n";
    renderControl.invalidate();
    return 0;
}
