// Installed only in explicitly loaded, trusted top-level apps.
((native, limit, managed) => {
    'use strict';
    const NativeError = Error, NativeTypeError = TypeError, NativeRangeError = RangeError;
    const NativePromise = Promise, NativeString = String;
    const NativeArrayBuffer = ArrayBuffer, NativeUint8Array = Uint8Array;
    const NativeUint8ClampedArray = Uint8ClampedArray, NativeDataView = DataView;
    const NativeImageData = ImageData;
    const assign = Object.assign, getPrototypeOf = Object.getPrototypeOf;
    const objectPrototype = Object.prototype, defineProperty = Object.defineProperty;
    const freeze = Object.freeze;
    const hasOwn = Function.call.bind(objectPrototype.hasOwnProperty);
    const isArray = Array.isArray, isView = NativeArrayBuffer.isView;
    const isFiniteNumber = Number.isFinite, isIntegerNumber = Number.isInteger;
    const jsonParse = JSON.parse, jsonStringify = JSON.stringify;
    const apply = Reflect.apply;
    const error = name => assign(new NativeError(name), {name});
    const aborted = Object.getOwnPropertyDescriptor(AbortSignal.prototype, 'aborted').get;
    const add = EventTarget.prototype.addEventListener;
    const remove = EventTarget.prototype.removeEventListener;
    const dvGetUint16 = Function.call.bind(NativeDataView.prototype.getUint16);
    const decode = data => typeof data === 'string' ? jsonParse(data) : data;
    function encode(value) {
        if (value instanceof NativeArrayBuffer) return new NativeUint8Array(value);
        if (isView(value))
            return new NativeUint8Array(value.buffer, value.byteOffset, value.byteLength);
        // Reject cycles, expansive shared graphs and unsupported values before
        // materializing an arbitrarily large JSON string. C checks UTF-8 bytes.
        let left = limit;
        function charge(n) {
            if ((left -= n) < 0) throw error('QuotaExceededError');
        }
        function quote(text) {
            if (text.length > left) throw error('QuotaExceededError');
            const s = jsonStringify(text);
            charge(s.length);
            return s;
        }
        function write(v, depth) {
            if (depth > 32) throw error('DataError');
            if (typeof v === 'string') return quote(v);
            if (v === null || typeof v === 'boolean' || isFiniteNumber(v)) {
                const s = NativeString(v);
                charge(s.length);
                return s;
            }
            if (typeof v !== 'object') throw error('DataError');
            const array = isArray(v);
            if (!array && getPrototypeOf(v) !== null &&
                getPrototypeOf(v) !== objectPrototype) throw error('DataError');
            charge(2);
            let s = array ? '[' : '{', first = true;
            function prefix() {
                if (!first) { charge(1); s += ','; }
                first = false;
            }
            if (array) {
                const n = v.length;
                if (n > left) throw error('QuotaExceededError');
                for (let i = 0; i < n; i++) { prefix(); s += write(v[i], depth + 1); }
            } else {
                for (const k in v) if (hasOwn(v, k)) {
                    prefix();
                    charge(1);
                    s += quote(k) + ':' + write(v[k], depth + 1);
                }
            }
            return s + (array ? ']' : '}');
        }
        return write(value, 0);
    }
    function invoke(method, argument = null, options = {}) {
        return new NativePromise((resolve, reject) => {
            const {signal, timeoutMs = 0} = options;
            if (!isIntegerNumber(timeoutMs) || timeoutMs < 0 || timeoutMs > 60000)
                throw error('RangeError');
            if (signal != null && apply(aborted, signal, [])) throw error('AbortError');
            const payload = encode(argument);
            let id;
            function abort() { native(1, id); }
            function finish(reason, data) {
                if (signal) apply(remove, signal, ['abort', abort]);
                if (reason) return reject(error(reason === true ? 'QuotaExceededError' : reason));
                try { resolve(decode(data)); } catch (_) { reject(error('DataError')); }
            }
            id = native(0, method, payload, finish, timeoutMs);
            if (typeof id !== 'number') throw error(id);
            if (signal) {
                try {
                    apply(add, signal, ['abort', abort, {__proto__: null, once: true}]);
                    if (apply(aborted, signal, [])) abort();
                } catch (e) { abort(); throw e; }
            }
        });
    }
    // A throwing listener is an ordinary uncaught error, as in a timer.
    const uncaught = globalThis.__tilefinchReportUncaught;
    function listen(op, name, fn) {
        if (typeof fn !== 'function') throw new NativeTypeError();
        const id = native(op, name, null, (reason, data) => {
            if (reason) return;
            try { fn(decode(data)); } catch (e) {
                if (typeof uncaught !== 'function') throw e;
                uncaught(e, 'application message');
            }
        });
        if (typeof id !== 'number') throw error(id);
        return () => { native(4, id); };
    }
    const api = {
        version: 1, invoke,
        supports: method => native(5, method),
        on: (name, fn) => listen(2, name, fn),
        watch: (name, fn) => listen(3, name, fn),
        surface(name, canvas) {
            const context = canvas.getContext('2d');
            if (!context) throw error('NotSupportedError');
            return listen(3, name, data => {
                if (!(data instanceof NativeArrayBuffer) || data.byteLength < 4) return;
                const header = new NativeDataView(data);
                const w = dvGetUint16(header, 0, true), h = dvGetUint16(header, 2, true);
                if (!w || !h || w !== canvas.width || h !== canvas.height ||
                    data.byteLength !== 4 + 4*w*h) return;
                context.putImageData(new NativeImageData(new NativeUint8ClampedArray(data, 4), w, h), 0, 0);
            });
        }
    };
    if (managed) {
        api.ready = () => native(-1, null);
        api.fail = () => native(-2, null);
        apply(add, globalThis, ['error', event => {
            if (event.target === globalThis && event.isTrusted)
                native(-3, event.message === 'out of memory');
        }]);
        apply(add, globalThis, ['unhandledrejection', event => {
            if (event.isTrusted) native(-3, null);
        }]);
    }
    /* STREAM_EXTENSION */
    defineProperty(globalThis, 'tilefinch', {__proto__: null, value: freeze(api)});
})
