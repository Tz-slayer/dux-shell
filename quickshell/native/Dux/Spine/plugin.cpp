#include "spine_scene_view.h"

#include <QQmlExtensionPlugin>
#include <qqml.h>

class DuxSpinePlugin final : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override
    {
        qmlRegisterType<SpineSceneView>(uri, 1, 0, "SpineSceneView");
        qmlRegisterType<SpineItem>(uri, 1, 0, "SpineItem");
    }
};

#include "plugin.moc"
