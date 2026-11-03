pragma Singleton

import Quickshell
import qs.Common
import qs.Services

Singleton {
    id: root

    readonly property var defaults: ({
            cardBackgrounds: false,
            seekbar: true,
            waveProgress: true,
            albumArtBackdrop: true,
            albumArtAccent: true,
            animatedArt: false,
            lyrics: true,
            smoothLyrics: true
        })

    readonly property string defaultPlayerStyle: "bento"
    readonly property string defaultArtStyle: "cookie"
    readonly property var playerStyles: [
        {
            "value": "bento",
            "text": "Bento"
        },
        {
            "value": "material",
            "text": "Material"
        }
    ]

    readonly property var titleFontDefaults: ({
            bento: "ui",
            material: "ui"
        })

    readonly property var stored: SettingsData.dashOptions?.media ?? ({})
    readonly property string defaultTitleFont: titleFontDefaults[stored.playerStyle ?? defaultPlayerStyle] ?? "ui"
    readonly property bool cardBackgrounds: stored.cardBackgrounds ?? defaults.cardBackgrounds
    readonly property bool waveProgress: stored.waveProgress ?? defaults.waveProgress
    readonly property bool albumArtBackdrop: stored.albumArtBackdrop ?? defaults.albumArtBackdrop
    readonly property bool albumArtAccent: stored.albumArtAccent ?? defaults.albumArtAccent
    readonly property bool animatedArt: stored.animatedArt ?? defaults.animatedArt

    readonly property var builtinLyricsProviders: [
        {
            id: "qq",
            text: I18n.tr("QQ Music"),
            defaultEnabled: true
        },
        {
            id: "netease",
            text: I18n.tr("NetEase Cloud Music"),
            defaultEnabled: true
        },
        {
            id: "betterlyrics",
            text: "Better Lyrics",
            defaultEnabled: true
        },
        {
            id: "unison",
            text: "Unison",
            defaultEnabled: true
        },
        {
            id: "lyricsplus",
            text: "LyricsPlus",
            defaultEnabled: true
        },
        {
            id: "kugou",
            text: "KuGou",
            defaultEnabled: true
        },
        {
            id: "lrclib",
            text: "LRCLIB",
            defaultEnabled: true
        },
        {
            id: "youtubemusic",
            text: "YouTube Music",
            defaultEnabled: true
        }
    ]
    readonly property var pluginLyricsProviders: {
        if (!DMSService.capabilities.includes("lyrics.plugins"))
            return [];
        const loaded = PluginService.loadedPlugins;
        const providers = [];
        for (const pluginId in loaded) {
            // LyricFlow has been migrated to native lyrics; don't expose its legacy adapter.
            if (pluginId === "lyricflow")
                continue;
            const plugin = loaded[pluginId];
            if (!plugin.lyrics?.command)
                continue;
            providers.push({
                id: "plugin_" + pluginId,
                text: I18n.trFor(pluginId, plugin.lyrics.name ?? plugin.name)
            });
        }
        return providers;
    }
    readonly property var lyricsProviderCatalog: builtinLyricsProviders.concat(pluginLyricsProviders)
    readonly property var lyricsProviders: {
        const saved = Array.isArray(SettingsData.mediaLyricsProviders) ? SettingsData.mediaLyricsProviders : [];
        const rows = [];
        const seen = new Set();
        for (const entry of saved) {
            const provider = lyricsProviderCatalog.find(provider => provider.id === entry?.id);
            if (!provider || seen.has(provider.id))
                continue;
            seen.add(provider.id);
            rows.push({
                id: provider.id,
                text: provider.text,
                enabled: entry ? entry.enabled === true : provider.defaultEnabled === true
            });
        }
        for (const provider of lyricsProviderCatalog) {
            if (!seen.has(provider.id))
                rows.push({
                    id: provider.id,
                    text: provider.text,
                    enabled: provider.defaultEnabled === true
                });
        }
        return rows;
    }
    readonly property var enabledLyricsProviders: lyricsProviders.filter(provider => provider.enabled).map(provider => provider.id)
    readonly property string lyricsProviderOrder: lyricsProviders.map(provider => provider.id).join(",")

    function setLyricsProviderEnabled(id, enabled) {
        SettingsData.set("mediaLyricsProviders", lyricsProviders.map(provider => ({
                    id: provider.id,
                    enabled: provider.id === id ? enabled : provider.enabled
                })));
    }

    function reorderLyricsProviders(indices) {
        SettingsData.set("mediaLyricsProviders", indices.map(index => ({
                    id: lyricsProviders[index].id,
                    enabled: lyricsProviders[index].enabled
                })));
    }
}
