#include "sandmesh.h"

#include <QQmlExtensionPlugin>
#include <qqml.h>

class DepthscapeSandTransitionPlugin final : public QQmlExtensionPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override
    {
        qmlRegisterType<SandMesh>(uri, 1, 0, "SandMesh");
    }
};

#include "plugin.moc"
