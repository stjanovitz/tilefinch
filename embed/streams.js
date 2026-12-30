// Inside the trusted bridge factory. Start lazily, and allow just one
// outstanding pull per iterator. Calling next() returns the previous credit.
if (native(6, 0)) api.stream = (name, {signal, timeoutMs = 0} = {}) => {
    if (!isIntegerNumber(timeoutMs) || timeoutMs < 0 || timeoutMs > 60000)
        throw new NativeRangeError('timeoutMs');
    if (signal != null) apply(aborted, signal, []); // validate before reserving anything
    let id = 0, closed = false, pending, failure;
    const done = () => ({done:true, value:undefined});
    function stop(reason) {
        if (closed) return;
        closed = true;
        if (id) native(9, id);
        if (signal) apply(remove, signal, ['abort', abort]);
        if (pending) {
            if (reason) pending.reject(reason);
            else pending.resolve(done());
            pending = undefined;
        } else failure = reason;
    }
    function abort() { stop(error('AbortError')); }
    function receive(reason, data) {
        if (reason || data === undefined) {
            id = 0; // native end/error already retired the stream
            stop(reason ? error(reason === true ? 'QuotaExceededError' : reason) : undefined);
            return;
        }
        const pull = pending;
        pending = undefined;
        pull.resolve({done:false, value:data});
    }
    return {
        [Symbol.asyncIterator]() { return this; },
        next() {
            return new NativePromise((resolve, reject) => {
                if (failure) { const e = failure; failure = undefined; return reject(e); }
                if (closed) return resolve(done());
                if (pending) return reject(error('InvalidStateError'));
                pending = {resolve, reject};
                try {
                    if (!id && signal) {
                        if (apply(aborted, signal, [])) return abort();
                        apply(add, signal, ['abort', abort, {__proto__: null, once: true}]);
                    }
                    const result = native(id ? 8 : 7, id || name, receive, timeoutMs);
                    if (typeof result !== 'number') stop(error(result));
                    else id = result;
                } catch (e) { stop(e); }
            });
        },
        async return() { stop(); return done(); },
        async throw(e) { stop(); throw e; }
    };
};
