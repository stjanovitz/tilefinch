// Generated local device adapter. A host without the SDK can inject a mock.
(function (schema, tag) {
    const api = globalThis.tilefinch, device = Object.create(null);
    const types = {bool:['Uint8',1], i32:['Int32',4], u32:['Uint32',4], f64:['Float64',8]};
    function record(fields) {
        const entries = Object.entries(fields);
        const size = entries.reduce((n, [,t]) => n + types[t][1], 4);
        return function convert(value, encode) {
            if (encode ? (!value || typeof value !== 'object' || Object.keys(value).length !== entries.length)
                       : (!(value instanceof ArrayBuffer) || value.byteLength !== size))
                throw TypeError('Invalid device record');
            const view = new DataView(encode ? new ArrayBuffer(size) : value);
            for (let i=0; i<4; i++) {
                if (encode) view.setUint8(i, tag[i]);
                else if (view.getUint8(i) !== tag[i]) throw TypeError('Different device contract');
            }
            let offset = 4;
            const out = {};
            for (const [key,t] of entries) {
                const [kind,width] = types[t];
                if (encode) {
                    if (!Object.prototype.hasOwnProperty.call(value,key)) throw TypeError(key);
                    view['set'+kind](offset, value[key], true);
                }
                let v = view['get'+kind](offset,true);
                if (!Number.isFinite(v) || (t === 'bool' && v > 1)) throw TypeError(key);
                if (t === 'bool') v = Boolean(v);
                if (encode && v !== value[key]) throw TypeError(key);
                out[key] = v;
                offset += width;
            }
            return encode ? view.buffer : out;
        };
    }
    for (const [name,s] of Object.entries(schema)) {
        if (s.request) {
            const request = record(s.request), reply = record(s.reply);
            device[name] = async value => {
                const bytes = request(value,true);
                if (api) return reply(await api.invoke(name, bytes));
                const result = await globalThis.DeviceMock[name](request(bytes));
                return reply(reply(result,true));
            };
        } else {
            const payload = record(s.state || s.event);
            device[name] = cb => api
                ? api[s.state ? 'watch' : 'on'](name, bytes => cb(payload(bytes)))
                : globalThis.DeviceMock[name](value => cb(payload(payload(value,true))));
        }
    }
    globalThis.Device = Object.freeze(device);
})(/*SPEC*/, /*TAG*/);
