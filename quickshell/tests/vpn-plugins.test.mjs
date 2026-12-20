import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const source = readFileSync(new URL("../Services/VPNService.qml", import.meta.url), "utf8");
const fetchPlugins = source.match(/^    function fetchPlugins\(\) \{\n[\s\S]*?^    \}/m)?.[0];
assert.ok(fetchPlugins);
const plain = value => JSON.parse(JSON.stringify(value));

function service() {
    const requests = [];
    const context = vm.createContext({
        available: true,
        pluginsLoading: false,
        plugins: [{name: "previous"}],
        allExtensions: ["previous"],
        log: {warn() {}},
        DMSService: {sendRequest: (method, params, callback) => requests.push(callback)}
    });
    vm.runInContext(fetchPlugins, context);
    return {context, reply: response => requests.at(-1)(response)};
}

for (const wrapped of [false, true]) {
    test(`VPN plugin ${wrapped ? "legacy wrapped" : "official array"} reply is normalized and deduplicates extensions`, () => {
        const {context, reply} = service();
        context.fetchPlugins();
        const plugins = [
            {name: "openvpn", fileExtensions: ["ovpn", "conf"]},
            {name: "wireguard", fileExtensions: ["conf"]}
        ];
        reply({result: wrapped ? {plugins} : plugins});
        assert.deepEqual(plain(context.plugins), plugins);
        assert.deepEqual(plain(context.allExtensions), ["ovpn", "conf"]);
        assert.equal(context.pluginsLoading, false);
        context.fetchPlugins();
        reply({result: wrapped ? {plugins: []} : []});
        assert.deepEqual(plain(context.plugins), []);
        assert.deepEqual(plain(context.allExtensions), []);
    });
}

test("invalid plugin list replies preserve the previous successful list without throwing", () => {
    for (const response of [null, {}, {result: null}, {result: {}}, {result: "invalid"}, {result: {plugins: {}}}]) {
        const {context, reply} = service();
        context.fetchPlugins();
        assert.doesNotThrow(() => reply(response));
        assert.deepEqual(plain(context.plugins), [{name: "previous"}]);
        assert.deepEqual(plain(context.allExtensions), ["previous"]);
        assert.equal(context.pluginsLoading, false);
    }
});

test("malformed plugin entries and extension fields cannot break the plugin callback", () => {
    const {context, reply} = service();
    context.fetchPlugins();
    assert.doesNotThrow(() => reply({result: [null, "bad", {name: "invalid", fileExtensions: "ovpn"}, {name: "valid", fileExtensions: [null, 12, "", "conf"]}]}));
    assert.deepEqual(plain(context.plugins).map(plugin => plugin.name), ["invalid", "valid"]);
    assert.deepEqual(plain(context.allExtensions), ["conf"]);
    assert.equal(context.pluginsLoading, false);
});
