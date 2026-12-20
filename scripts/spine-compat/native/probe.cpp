#include "geometry_validation.h"
#include <spine/spine.h>
#include <spine/SkeletonRenderer.h>
#include <spine/Version.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

namespace spine {
SpineExtension *getDefaultExtension() { return new DefaultSpineExtension(); }
}

namespace {
struct Texture {
    QString path;
    QImage image;
};
class ImageLoader final : public spine::TextureLoader {
public:
    QJsonArray pages;
    std::vector<std::unique_ptr<Texture>> textures;
    void load(spine::AtlasPage &page, const spine::String &path) override {
        auto texture = std::make_unique<Texture>();
        texture->path = QFileInfo(QString::fromUtf8(path.buffer())).absoluteFilePath();
        if (!texture->image.load(texture->path))
            throw std::runtime_error("PNG decode failed: " + texture->path.toStdString());
        if ((page.width && page.width != texture->image.width()) ||
            (page.height && page.height != texture->image.height()))
            throw std::runtime_error("atlas page dimensions differ from PNG: " + texture->path.toStdString());
        page.width = texture->image.width();
        page.height = texture->image.height();
        page.texture = texture.get();
        pages.append(QJsonObject{{"path", texture->path}, {"width", page.width},
                                  {"height", page.height}, {"pma", page.pma}});
        textures.push_back(std::move(texture));
    }
    void unload(void *) override {}
};

struct Options {
    QString json;
    QString atlas;
    QString skin;
    QString animation;
    QString snapshot;
    double frame = 0;
};
Options options(const QStringList &arguments) {
    if (arguments.size() < 3)
        throw std::runtime_error("usage: probe <json> <atlas> [skin[,skin]] [animation] [--snapshot path] [--frame seconds]");
    Options value{arguments[1], arguments[2], {}, {}, {}, 0};
    int positional = 0;
    for (int i = 3; i < arguments.size(); ++i) {
        const QString part = arguments[i];
        if (part == "--snapshot" || part == "--frame") {
            if (++i >= arguments.size())
                throw std::runtime_error("missing value for " + part.toStdString());
            if (part == "--snapshot") value.snapshot = arguments[i];
            else {
                bool valid = false;
                value.frame = arguments[i].toDouble(&valid);
                if (!valid || !std::isfinite(value.frame) || value.frame < 0)
                    throw std::runtime_error("frame time must be finite and non-negative");
            }
        } else if (part.startsWith("--")) {
            throw std::runtime_error("unknown option: " + part.toStdString());
        } else if (positional++ == 0) value.skin = part;
        else if (positional == 2) value.animation = part;
        else throw std::runtime_error("too many positional arguments");
    }
    return value;
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("cannot read " + path.toStdString());
    return file.readAll();
}
void writeJson(const QString &path, const QJsonObject &object) {
    QFile file(path);
    const QByteArray data = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
        throw std::runtime_error("cannot write snapshot " + path.toStdString());
}

template<class T> QJsonArray array(const T *values, int count) {
    QJsonArray result;
    for (int i = 0; i < count; ++i) result.append(double(values[i]));
    return result;
}
struct Bounds {
    double minX = std::numeric_limits<double>::infinity();
    double minY = minX;
    double maxX = -minX;
    double maxY = -minX;
    void add(const float *points, int vertices) {
        for (int i = 0; i < vertices; ++i) {
            minX = std::min(minX, double(points[i * 2]));
            minY = std::min(minY, double(points[i * 2 + 1]));
            maxX = std::max(maxX, double(points[i * 2]));
            maxY = std::max(maxY, double(points[i * 2 + 1]));
        }
    }
    QJsonArray json() const {
        return std::isfinite(minX) ? QJsonArray{minX, minY, maxX, maxY} : QJsonArray{};
    }
};
struct Frame {
    int triangles = 0;
    int commands = 0;
    QByteArray hash;
    QJsonArray geometry;
};
Frame inspect(spine::RenderCommand *command, Bounds &bounds, bool snapshot) {
    Frame frame;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (; command; command = command->next) {
        validateGeometry(command->positions, command->uvs, command->numVertices,
                         command->indices, command->numIndices);
        if (command->numVertices && (!command->texture || !command->colors || !command->darkColors))
            throw std::runtime_error("render command is missing texture or color buffers");
        const auto *texture = static_cast<Texture *>(command->texture);
        bounds.add(command->positions, command->numVertices);
        frame.triangles += command->numIndices / 3;
        ++frame.commands;
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(command->positions), command->numVertices * 2 * sizeof(float)));
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(command->uvs), command->numVertices * 2 * sizeof(float)));
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(command->indices), command->numIndices * sizeof(uint16_t)));
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(command->colors), command->numVertices * sizeof(uint32_t)));
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(command->darkColors), command->numVertices * sizeof(uint32_t)));
        hash.addData(QByteArray::number(int(command->blendMode)));
        if (texture) hash.addData(texture->path.toUtf8());
        if (!snapshot) continue;
        frame.geometry.append(QJsonObject{
            {"positions", array(command->positions, command->numVertices * 2)},
            {"uvs", array(command->uvs, command->numVertices * 2)},
            {"colors", array(command->colors, command->numVertices)},
            {"darkColors", array(command->darkColors, command->numVertices)},
            {"indices", array(command->indices, command->numIndices)},
            {"blendMode", int(command->blendMode)}, {"texture", texture ? texture->path : QString{}}});
    }
    frame.hash = hash.result().toHex();
    return frame;
}

void pose(spine::Skeleton &skeleton, spine::AnimationState &state, float delta) {
    skeleton.update(delta);
    state.update(delta);
    state.apply(skeleton);
    skeleton.updateWorldTransform(spine::Physics_Update);
}

void setupPose(spine::Skeleton &skeleton) {
#if SPINE_PROBE_43
    skeleton.setupPose();
#else
    skeleton.setToSetupPose();
#endif
}

void selectSkin(spine::SkeletonData &data, spine::Skeleton &skeleton,
                spine::Skin &combined, const QString &selection) {
    if (!selection.isEmpty()) {
        for (const auto &name : selection.split(',')) {
            const QByteArray encoded = name.toUtf8();
            spine::Skin *skin = data.findSkin(encoded.constData());
            if (!skin) throw std::runtime_error("unknown skin: " + name.toStdString());
#if SPINE_PROBE_43
            combined.addSkin(*skin);
#else
            combined.addSkin(skin);
#endif
        }
        skeleton.setSkin(&combined);
    }
    setupPose(skeleton);
}

struct PoseSession {
    spine::Skin combined{"probe-combined"};
    spine::Skeleton skeleton;
    spine::AnimationStateData stateData;
    spine::AnimationState state;

    PoseSession(spine::SkeletonData &data, const QString &skin)
#if SPINE_PROBE_43
        : skeleton(data), stateData(data), state(stateData) {
#else
        : skeleton(&data), stateData(&data), state(&stateData) {
#endif
        selectSkin(data, skeleton, combined, skin);
    }
};

struct SelectedAnimation {
    spine::Animation *animation = nullptr;
    QString name;
    double duration = 0;
};
SelectedAnimation selectAnimation(spine::SkeletonData &data, const Options &opts) {
    SelectedAnimation result;
    result.name = opts.animation.isEmpty() && data.getAnimations().size()
        ? QString::fromUtf8(data.getAnimations()[0]->getName().buffer()) : opts.animation;
    if (!result.name.isEmpty()) {
        const QByteArray encoded = result.name.toUtf8();
        result.animation = data.findAnimation(encoded.constData());
        if (!result.animation)
            throw std::runtime_error("unknown animation: " + result.name.toStdString());
        result.duration = result.animation->getDuration();
    }
    if (!std::isfinite(result.duration) || result.duration < 0 || result.duration > 3600)
        throw std::runtime_error("animation duration outside probe limit (0..3600 seconds)");
    if (opts.frame > result.duration)
        throw std::runtime_error("snapshot frame exceeds animation duration");
    return result;
}

void startAnimation(spine::AnimationState &state, spine::Animation *animation) {
    if (!animation) return;
#if SPINE_PROBE_43
    state.setAnimation(0, *animation, false);
#else
    state.setAnimation(0, animation, false);
#endif
}

QJsonObject metadata(spine::SkeletonData &data) {
    QJsonArray skins, animations;
    for (size_t i = 0; i < data.getSkins().size(); ++i)
        skins.append(QString::fromUtf8(data.getSkins()[i]->getName().buffer()));
    for (size_t i = 0; i < data.getAnimations().size(); ++i) {
        auto *animation = data.getAnimations()[i];
        animations.append(QJsonObject{{"name", QString::fromUtf8(animation->getName().buffer())},
                                      {"duration", animation->getDuration()}});
    }
    return {{"bones", int(data.getBones().size())}, {"slots", int(data.getSlots().size())},
            {"skins", skins}, {"animations", animations}};
}

struct Sampling {
    int samples = 0;
    int minTriangles = std::numeric_limits<int>::max();
    int maxTriangles = 0;
    int changes = 0;
    int maxCommands = 0;
    Bounds bounds;
};
Sampling sampleAnimation(PoseSession &session, const SelectedAnimation &animation) {
    Sampling result;
    result.samples = int(std::ceil(animation.duration * 60)) + 1;
    spine::SkeletonRenderer renderer;
    QByteArray previous;
    double last = 0;
    startAnimation(session.state, animation.animation);
    for (int index = 0; index < result.samples; ++index) {
        const double time = std::min(index / 60.0, animation.duration);
        pose(session.skeleton, session.state, float(time - last));
        const Frame frame = inspect(renderer.render(session.skeleton), result.bounds, false);
        result.minTriangles = std::min(result.minTriangles, frame.triangles);
        result.maxTriangles = std::max(result.maxTriangles, frame.triangles);
        result.maxCommands = std::max(result.maxCommands, frame.commands);
        if (index && previous != frame.hash) ++result.changes;
        previous = frame.hash;
        last = time;
    }
    return result;
}

void snapshot(spine::SkeletonData &data, const SelectedAnimation &animation, const Options &opts) {
    if (opts.snapshot.isEmpty()) return;
    // A fresh session also resets skeleton time and physics history after full-animation sampling.
    PoseSession session(data, opts.skin);
    startAnimation(session.state, animation.animation);
    pose(session.skeleton, session.state, 0);
    double time = 0;
    while (time < opts.frame) {
        const double step = std::min(1.0 / 60, opts.frame - time);
        pose(session.skeleton, session.state, float(step));
        time += step;
    }
    spine::SkeletonRenderer renderer;
    Bounds bounds;
    const Frame frame = inspect(renderer.render(session.skeleton), bounds, true);
    writeJson(opts.snapshot, {{"commands", frame.geometry}, {"bounds", bounds.json()},
                             {"time", opts.frame}, {"skin", opts.skin}, {"animation", animation.name},
                             {"runtime", SPINE_VERSION_STRING}});
}

std::unique_ptr<spine::SkeletonData> parseData(spine::Atlas &atlas, const QByteArray &contents) {
#if SPINE_PROBE_43
    spine::SkeletonJson parser(atlas);
#else
    spine::SkeletonJson parser(&atlas);
#endif
    std::unique_ptr<spine::SkeletonData> data(parser.readSkeletonData(contents.constData()));
    if (!data) {
        const char *message = parser.getError().buffer();
        throw std::runtime_error("skeleton parse failed: " + std::string(message ? message : "unknown parser error"));
    }
    return data;
}

QJsonObject report(const Options &opts, spine::SkeletonData &data, const ImageLoader &loader,
                   const QJsonObject &source, const SelectedAnimation &animation, const Sampling &sample) {
    QJsonObject result = metadata(data);
    const QJsonObject checks{
        {"status", "geometry-probe-passed"}, {"runtime", SPINE_VERSION_STRING},
        {"runtimeRevision", PROBE_RUNTIME_REVISION}, {"sourceVersion", source["skeleton"].toObject()["spine"]},
        {"json", QFileInfo(opts.json).absoluteFilePath()}, {"pages", loader.pages},
        {"selectedSkin", opts.skin}, {"selectedAnimation", animation.name},
        {"duration", animation.duration}, {"fps", 60}, {"samples", sample.samples},
        {"minTriangles", sample.minTriangles}, {"maxTriangles", sample.maxTriangles},
        {"maxCommands", sample.maxCommands}, {"geometryChanges", sample.changes},
        {"bounds", sample.bounds.json()}, {"finiteVertices", true}, {"finiteUVs", true}, {"indicesInBounds", true},
        {"limitation", "CPU parse and sampled geometry only; not runtime support certification or visual equivalence."}};
    for (auto entry = checks.constBegin(); entry != checks.constEnd(); ++entry)
        result.insert(entry.key(), entry.value());
    return result;
}

QJsonObject run(const Options &opts) {
    const QByteArray contents = readFile(opts.json);
    QJsonParseError error;
    const auto source = QJsonDocument::fromJson(contents, &error);
    if (error.error != QJsonParseError::NoError || !source.isObject())
        throw std::runtime_error("invalid skeleton JSON: " + error.errorString().toStdString());
    readFile(opts.atlas);
    ImageLoader loader;
    const QByteArray atlasPath = QFileInfo(opts.atlas).absoluteFilePath().toUtf8();
    spine::Atlas atlas(atlasPath.constData(), &loader);
    if (!atlas.getPages().size()) throw std::runtime_error("atlas contains no pages");
    const auto data = parseData(atlas, contents);
    PoseSession session(*data, opts.skin);
    const auto animation = selectAnimation(*data, opts);
    const auto sample = sampleAnimation(session, animation);
    snapshot(*data, animation, opts);
    return report(opts, *data, loader, source.object(), animation, sample);
}

}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        const auto result = run(options(app.arguments()));
        std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
        return 0;
    } catch (const std::exception &error) {
        std::cout << QJsonDocument(QJsonObject{{"status", "failed"}, {"error", QString::fromUtf8(error.what())},
            {"runtime", SPINE_VERSION_STRING}}).toJson(QJsonDocument::Compact).constData() << '\n';
        return 1;
    }
}
