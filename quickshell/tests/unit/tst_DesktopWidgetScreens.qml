import QtQuick
import QtTest
import "../../Common/DesktopWidgetScreens.js" as WidgetScreens

TestCase {
    name: "DesktopWidgetScreens"

    readonly property var screens: [
        {name: "DP-1", model: "Shared"},
        {name: "DP-2", model: "Shared"}
    ]

    function test_explicitOwners() {
        const instance = {id: "clock", config: {displayPreferences: ["DP-1", "DP-2"]}};
        const owners = WidgetScreens.targets(instance, {}, screens, "name");
        compare(owners.map(owner => owner.name), ["DP-1", "DP-2"]);
    }

    function test_pendingModelExpandsToNewScreen() {
        const instance = {
            id: "clock", screenName: "DP-1", pendingScreenKeys: ["Shared-1"],
            config: {displayPreferences: [{name: "DP-1", model: "Shared", modelIndex: 0}]}
        };
        const expanded = WidgetScreens.expandPending(instance, screens, [instance], {}, new Set(["clock"]), "model");
        compare(expanded.map(owner => owner.screenName), ["DP-1", "DP-2"]);
        verify(!expanded[0].pendingScreenKeys);
    }

    function test_splitPreservesBackgroundStackAndIsIdempotent() {
        const instances = [{id: "clock", config: {displayPreferences: ["all"]}}];
        const result = WidgetScreens.split(instances, {}, ["other", "clock"], screens, "name");
        compare(result.instances.map(owner => owner.screenName), ["DP-1", "DP-2"]);
        compare(result.backgroundOrder, ["other", "clock", result.instances[1].id]);
        compare(instances[0].screenName, undefined);
        compare(WidgetScreens.split(result.instances, result.positions, result.backgroundOrder, screens, "name"), null);
    }
}
