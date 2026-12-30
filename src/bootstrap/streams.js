(() => {
  /* Loaded after the page may have replaced these globals: build
     errors, promises and platform objects with the constructors
     hardening.js captured. */
  const { defineProperty, getOwnPropertyDescriptor, ownKeys, push, shift,
    unshift, splice, u8Set, u8Subarray, u8Slice, mathMin, mathTrunc,
    mathFloor, isInteger, promiseThen, primordials,
    TypeError, RangeError, Promise, ArrayBuffer, Uint8Array,
    TextEncoder, TextDecoder, AbortSignal, AbortController, abortController,
    controllerSignal } = globalThis.__tilefinchEventInterfaces;
  const { SafeWeakSet } = primordials;
  let readableState, isReadableStream, invalidateRequest;
  const validateCallbacks = (target, names) => {
    for (let i = 0; i < names.length; i++) {
      const value = target[names[i]];
      if (value !== undefined && typeof value !== "function")
        throw new TypeError("Stream callback must be a function");
    }
  };
  const streamQueueLimit = 64 * __tilefinchResourceScale,
    streamByteLimit = 256 * 1024,
    compressionByteLimit = 1024 * 1024,
    compressionNative = globalThis.__tilefinchCompressionRun,
    heapSnapshot = globalThis.__tilefinchHeapMemorySnapshot,
    largeStreamEndpoints = new SafeWeakSet(),
    handledRejection = (reason) => {
      const promise = Promise.reject(reason);
      promiseThen(promise, undefined, () => {});
      return promise;
    },
    initializeStreamOwner = (owner, status, error) => {
      owner._closeResolve = owner._closeReject = null;
      if (status === "closed") owner.closed = Promise.resolve();
      else if (status === "errored") owner.closed = handledRejection(error);
      else {
        owner.closed = new Promise((resolve, reject) => {
          owner._closeResolve = resolve;
          owner._closeReject = reject;
        });
        promiseThen(owner.closed, undefined, () => {});
      }
    },
    finishStreamOwner = (owner, error, failed = false) => {
      if (!owner?._closeReject) return;
      const settle = failed ? owner._closeReject : owner._closeResolve;
      owner._closeResolve = owner._closeReject = null;
      settle(error);
    },
    releaseStreamOwner = (owner, error) => {
      /* Completion belongs to this lock, not to a later reader/writer.
         Do not attach another reaction to a stream-wide pending promise. */
      if (owner._closeReject) finishStreamOwner(owner, error, true);
      else owner.closed = handledRejection(error);
    },
    chunkBytes = (value) => {
      if (value instanceof ArrayBuffer) return value.byteLength;
      if (ArrayBuffer.isView(value)) return value.byteLength;
      if (typeof value === "string") return value.length * 2;
      return 64;
    },
    /* A queue may grow past its high-water mark, as the Streams Standard
       allows (desiredSize goes negative and pulls stop); the realm's memory
       is what bounds it. Each further mark's worth of queued bytes checks
       that the realm would still keep a mark's worth of heap free. */
    queueFits = (queued, bytes, mark) => {
      const next = queued + bytes;
      if (next <= mark || mathFloor(next / mark) === mathFloor(queued / mark))
        return true;
      const values = heapSnapshot?.();
      return values ? values[0] - values[1] - bytes >= mark
        : next <= mark * 16;
    },
    closeReadableStream = (stream, cancel = false) => {
      const state = readableState(stream);
      if (state.status !== "readable") return;
      if (state.bytes && !cancel) {
        const pending = state.reads[0];
        if (pending?.request) {
          // Revoke the producer's view even when returning an empty EOF view.
          try { pending.buffer = transferBuffer(pending.buffer); }
          catch (error) { failReadableStream(stream, error); throw error; }
        }
        if (pending?.filled) {
          if (pending.filled % pending.stride) {
            const error = new TypeError("Partial byte stream element");
            failReadableStream(stream, error);
            throw error;
          }
          finishBytes(state, true);
        }
      }
      state.status = "closed";
      while (state.reads.length) {
        const read = shift(state.reads);
        if (read.request) invalidateRequest(read, !cancel);
        read.resolve({ done: true, value: cancel || !read.buffer || read.auto
          ? undefined : new read.ctor(read.buffer, read.offset, 0) });
      }
      finishStreamOwner(state.reader);
    },
    failReadableStream = (stream, reason) => {
      const state = readableState(stream);
      if (state.status !== "readable") return;
      state.status = "errored";
      state.error = reason;
      state.queue.length = 0;
      state.queueBytes = 0;
      state.queueSize = 0;
      while (state.reads.length) {
        const read = shift(state.reads);
        if (read.request) invalidateRequest(read);
        read.reject(reason);
      }
      finishStreamOwner(state.reader, reason, true);
    },
    requestReadableStreamPull = (stream) => {
      const state = readableState(stream);
      if (
        !state.started || state.closeRequested || state.status !== "readable" ||
        typeof state.source.pull !== "function" ||
        (!state.reads.length && state.highWaterMark - state.queueSize <= 0)
      )
        return;
      if (state.pulling) {
        state.pullAgain = true;
        return;
      }
      state.pulling = true;
      try {
        promiseThen(
          Promise.resolve(state.source.pull(state.controller)),
          () => {
            state.pulling = false;
            if (state.pullAgain) {
              state.pullAgain = false;
              requestReadableStreamPull(stream);
            }
          },
          (reason) => {
            state.pulling = false;
            state.pullAgain = false;
            failReadableStream(stream, reason);
          },
        );
      } catch (reason) {
        state.pulling = false;
        state.pullAgain = false;
        failReadableStream(stream, reason);
      }
    },
    readReadableStream = (stream) => {
      const state = readableState(stream);
      /* A body becomes disturbed when a read is attempted, not merely when a
         reader locks it. Fetch exposes that distinction through bodyUsed. */
      state.disturbed = true;
      if (state.status === "closed")
        return Promise.resolve({ done: true, value: undefined });
      if (state.status === "errored") return Promise.reject(state.error);
      if (state.queue.length) {
        const entry = shift(state.queue);
        state.queueBytes -= entry.bytes;
        state.queueSize = state.queue.length ? state.queueSize - entry.size : 0;
        if (state.closeRequested && !state.queue.length)
          closeReadableStream(stream);
        else requestReadableStreamPull(stream);
        return Promise.resolve({ done: false, value: entry.value });
      }
      if (state.reads.length >= streamQueueLimit)
        return Promise.reject(new RangeError("pending read limit exceeded"));
      if (state.autoAllocate && __tilefinchResourceScale > 1
          && !__tilefinchMayGrow(0, state.autoAllocate + streamByteLimit))
        // A burst of outstanding reads can otherwise multiply the chunk
        // allowance by the read count. Keep room against obtainable heap
        // (including the page Budget, collecting once before refusing).
        return Promise.reject(new RangeError("automatic read exceeds available memory"));
      if (state.autoAllocate)
        return readBytes(stream, new Uint8Array(state.autoAllocate), 1, true);
      const promise = new Promise((resolve, reject) => {
        push(state.reads, { __proto__:null, resolve, reject });
      });
      requestReadableStreamPull(stream);
      return promise;
    },
    cancelReadableStream = (stream, reason) => {
      const state = readableState(stream);
      state.disturbed = true;
      if (state.status === "closed") return Promise.resolve();
      if (state.status === "errored") return Promise.reject(state.error);
      state.queue.length = 0;
      state.queueBytes = 0;
      state.queueSize = 0;
      closeReadableStream(stream, true);
      try {
        return Promise.resolve(
          typeof state.source.cancel === "function"
            ? state.source.cancel(reason)
            : undefined,
        );
      } catch (error) {
        return Promise.reject(error);
      }
    };
  const attachReader = (reader, stream, byob) => {
    if (!isReadableStream(stream))
      throw new TypeError("invalid readable stream");
    const state = readableState(stream);
    if (byob && !state.bytes) throw new TypeError("Not a byte stream");
    if (state.locked) throw new TypeError("stream is locked");
    initializeStreamOwner(reader, state.status, state.error);
    state.reader = reader;
    state.locked = true;
    return stream;
  };
  const releaseReaderLock = (reader, stream) => {
    if (!stream) return;
    const state = readableState(stream);
    const error = new TypeError("reader lock released");
    const partial = state.reads[0];
    if (state.bytes && partial?.filled) {
      // The next reader must still see the bytes supplied before release;
      // if the producer already detached the buffer, still release the lock.
      try {
        const size = partial.filled;
        const value = u8Slice(new Uint8Array(partial.buffer, partial.offset, size));
        unshift(state.queue, {value, size, bytes:size});
        state.queueSize = state.queueBytes += size;
      } catch (_) {}
    }
    releaseStreamOwner(reader, error);
    if (state.reads.length) {
      const pending = splice(state.reads, 0);
      for (let i = 0; i < pending.length; i++) {
        const read = pending[i];
        if (read.request) invalidateRequest(read);
        read.reject(error);
      }
    }
    state.reader = null;
    state.locked = false;
  };
  class ReadableStreamDefaultReader {
    #stream;
    constructor(stream) {
      this.#stream = attachReader(this, stream, false);
    }
    cancel(reason) {
      const stream = this.#stream;
      if (!stream) return Promise.reject(new TypeError("reader has no stream"));
      return cancelReadableStream(stream, reason);
    }
    releaseLock() {
      const stream = this.#stream;
      if (!stream) return;
      this.#stream = null;
      releaseReaderLock(this, stream);
    }
    read() {
      const stream = this.#stream;
      if (!stream) return Promise.reject(new TypeError("reader has no stream"));
      return readReadableStream(stream);
    }
  }
  const { transferBuffer, viewInfo, arrayBufferByteLength } =
    globalThis.__tilefinchWorkerCloneIntrinsics;
  // Keep partial reads on the stream's existing bounded FIFO. A request
  // lends the producer only the unfilled suffix of the transferred view.
  const finishBytes = (state, eof = false) => {
    const read = state.reads[0];
    const value = new read.ctor(read.buffer, read.offset, read.filled / read.stride);
    if (read.request) invalidateRequest(read, eof);
    shift(state.reads);
    read.resolve({done:false, value});
  };
  const drainBytes = stream => {
    const state = readableState(stream);
    while (state.queue.length && state.reads.length) {
      const read = state.reads[0], chunk = state.queue[0];
      if (!read.buffer) {
        shift(state.reads).resolve({done:false, value:chunk.value});
        shift(state.queue);
        state.queueBytes -= chunk.bytes;
        continue;
      }
      if (read.request) {
        read.buffer = transferBuffer(read.buffer);
        invalidateRequest(read);
      }
      let n = mathMin(chunk.bytes, read.size - read.filled);
      if (read.filled + n >= read.minimum)
        n -= (read.filled + n) % read.stride;
      u8Set(new Uint8Array(read.buffer, read.offset + read.filled, n),
        u8Subarray(chunk.value, 0, n));
      read.filled += n;
      state.queueBytes -= n;
      chunk.bytes -= n;
      chunk.size = chunk.bytes;
      if (!chunk.bytes) shift(state.queue);
      else chunk.value = u8Subarray(chunk.value, n);
      if (read.filled >= read.minimum) finishBytes(state);
    }
    state.queueSize = state.queueBytes;
    if (state.closeRequested && !state.queue.length) closeReadableStream(stream);
    else requestReadableStreamPull(stream);
  };
  const readBytes = async (stream, view, min, auto = false) => {
    if (!isReadableStream(stream)) throw new TypeError("reader has no stream");
    const state = readableState(stream);
    if (!state.bytes) throw new TypeError("Not a byte stream");
    const info = viewInfo(view), backing = info[0], offset = info[1],
      size = info[2], ctor = info[3];
    const stride = ctor.BYTES_PER_ELEMENT || 1;
    if (!size || !min) throw new TypeError("Empty byte stream read");
    if (min > size / stride || min < 0 || !isInteger(min))
      throw new RangeError("Invalid minimum read");
    state.disturbed = true;
    if (state.status === "errored") throw state.error;
    if (state.reads.length >= streamQueueLimit)
      throw new RangeError("pending read limit exceeded");
    const buffer = auto ? backing : transferBuffer(backing);
    if (state.status === "closed")
      return {done:true, value:new ctor(buffer, offset, 0)};
    return new Promise((resolve, reject) => {
      push(state.reads, {__proto__:null, buffer, offset, size, stride, ctor, minimum:min * stride,
        capacity:arrayBufferByteLength(buffer), auto, filled:0, request:null, resolve, reject});
      try { drainBytes(stream); } catch (error) { failReadableStream(stream, error); }
    });
  };
  const byobToken = {};
  class ReadableStreamBYOBRequest {
    #stream;
    #read;
    #view;
    #eof = false;
    static {
      invalidateRequest = (read, eof = false) => {
        const request = read.request;
        request.#eof = eof;
        request.#stream = request.#read = request.#view = read.request = null;
      };
    }
    constructor(token, stream, read) {
      if (token !== byobToken) throw new TypeError("Illegal constructor");
      this.#stream = stream;
      this.#read = read;
      this.#view = new Uint8Array(read.buffer, read.offset + read.filled, read.size - read.filled);
    }
    get view() { return this.#view; }
    respondWithNewView(view) {
      const info = viewInfo(view), buffer = info[0], offset = info[1], size = info[2];
      if (size === 0 && this.#eof) { this.#eof = false; return; }
      if (!this.#view) throw new TypeError("Inactive request");
      const read = this.#read;
      if (offset !== read.offset + read.filled ||
          arrayBufferByteLength(buffer) !== read.capacity)
        throw new RangeError("Mismatched view");
      this.#respond(size, buffer);
    }
    respond(n) {
      n = mathTrunc(+n);
      // The EOF read is already settled by close(). Permit the producer's
      // final zero acknowledgement without retaining the stream or buffer.
      if (n === 0 && this.#eof) { this.#eof = false; return; }
      this.#respond(n, this.#read?.buffer);
    }
    #respond(n, buffer) {
      const read = this.#read, stream = this.#stream;
      if (!this.#view || !n) throw new TypeError("Inactive or empty response");
      if (n < 0 || n > read.size - read.filled) throw new RangeError("Invalid response size");
      const replacing = buffer !== read.buffer;
      let transferred;
      if (replacing) {
        // Detach the original lent buffer if the producer has not already
        // transferred it, and preserve any previously filled prefix bytes.
        let prior = null;
        if (arrayBufferByteLength(read.buffer)) prior = transferBuffer(read.buffer);
        transferred = transferBuffer(buffer);
        if (read.filled && prior) {
          u8Set(new Uint8Array(transferred, read.offset, read.filled),
            new Uint8Array(prior, read.offset, read.filled));
        }
      } else {
        transferred = transferBuffer(buffer);
      }
      read.buffer = transferred;
      invalidateRequest(read);
      read.filled += n;
      const state = readableState(stream);
      if (read.filled >= read.minimum) {
        const extra = read.filled % read.stride;
        if (extra) {
          read.filled -= extra;
          const value = u8Slice(new Uint8Array(read.buffer, read.offset + read.filled, extra));
          push(state.queue, {value, bytes:extra, size:extra});
          state.queueBytes += extra;
        }
        finishBytes(state);
      }
      try { drainBytes(stream); }
      catch (error) { failReadableStream(stream, error); throw error; }
    }
  }
  class ReadableStreamBYOBReader {
    #stream;
    constructor(stream) {
      this.#stream = attachReader(this, stream, true);
    }
    cancel(reason) {
      const stream = this.#stream;
      if (!stream) return Promise.reject(new TypeError("reader has no stream"));
      return cancelReadableStream(stream, reason);
    }
    releaseLock() {
      const stream = this.#stream;
      if (!stream) return;
      this.#stream = null;
      releaseReaderLock(this, stream);
    }
    async read(view, options = {}) {
      const stream = this.#stream;
      if (!stream) throw new TypeError("reader has no stream");
      const min = options?.min;
      return readBytes(stream, view, min === undefined ? 1 : mathTrunc(+min));
    }
  }
  const byteQueueDelta = (state, length) => {
    let remaining = length;
    for (let i = 0; i < state.reads.length && remaining > 0; i++) {
      const read = state.reads[i];
      if (!read.buffer) return 0;
      const room = read.size - read.filled;
      remaining = room >= remaining ? 0 : remaining - room;
    }
    return remaining;
  };
  class ReadableByteStreamController {
    #stream;
    constructor(token, stream) {
      if (token !== byobToken) throw new TypeError("Illegal constructor");
      this.#stream = stream;
    }
    get byobRequest() {
      const read = readableState(this.#stream).reads[0];
      if (!read?.buffer) return null;
      return read.request ??= new ReadableStreamBYOBRequest(byobToken, this.#stream, read);
    }
    get desiredSize() { return desiredSize(readableState(this.#stream)); }
    close() { closeController(this.#stream); }
    error(reason) { failReadableStream(this.#stream, reason); }
    enqueue(value) {
      const state = readableState(this.#stream);
      if (state.status !== "readable" || state.closeRequested)
        throw new TypeError("stream is not readable");
      const info = viewInfo(value), backing = info[0], offset = info[1], length = info[2];
      if (!length) throw new TypeError("Empty byte chunk");
      const queuedDelta = byteQueueDelta(state, length);
      if (queuedDelta > 0 && !queueFits(state.queueBytes, queuedDelta, streamByteLimit)) {
        const error = new RangeError("stream queue exceeds available memory");
        failReadableStream(this.#stream, error);
        throw error;
      }
      const chunk = new Uint8Array(transferBuffer(backing), offset, length);
      push(state.queue, {value:chunk, bytes:length, size:length});
      state.queueBytes += length;
      try { drainBytes(this.#stream); }
      catch (error) { failReadableStream(this.#stream, error); throw error; }
    }
  }
  const desiredSize = state => state.status === "errored" ? null
    : state.status === "closed" ? 0 : state.highWaterMark - state.queueSize;
  const closeController = stream => {
    const state = readableState(stream);
    if (state.status !== "readable" || state.closeRequested)
      throw new TypeError("stream cannot close");
    state.closeRequested = true;
    if (!state.queue.length) closeReadableStream(stream);
  };
  class ReadableStream {
    #state;
    static {
      readableState = (stream) => stream.#state;
      isReadableStream = (value) =>
        typeof value === "object" && value !== null && #state in value;
    }
    constructor(source = {}, strategy = {}) {
      /* The queuing strategy: by default one chunk, as in the Streams
         Standard. desiredSize is the mark less the queued size; memory is
         accounted separately in queueBytes (queueFits). */
      validateCallbacks(source ?? {}, ["start", "pull", "cancel"]);
      const type = source?.type;
      if (type !== undefined && type !== "bytes") throw new TypeError("Invalid stream type");
      const bytes = type === "bytes";
      const mark = strategy?.highWaterMark === undefined ? (bytes ? 0 : 1)
          : Number(strategy.highWaterMark),
        size = strategy?.size;
      if (bytes && size !== undefined) throw new RangeError("Byte streams use byte lengths");
      const alloc = bytes ? source.autoAllocateChunkSize : undefined;
      const autoAllocate = alloc === undefined ? 0 : mathTrunc(+alloc);
      if (alloc !== undefined && !(autoAllocate > 0 && autoAllocate <= streamByteLimit * __tilefinchResourceScale))
        throw new TypeError("Invalid automatic chunk size");
      if (Number.isNaN(mark) || mark < 0)
        throw new RangeError("invalid highWaterMark");
      if (size !== undefined && typeof size !== "function")
        throw new TypeError("strategy size must be a function");
      const stream = this,
        state = {
          reader: null,
          controller: null,
          closeRequested: false,
          disturbed: false,
          error: null,
          highWaterMark: mark,
          bytes, autoAllocate,
          locked: false,
          pullAgain: false,
          pulling: false,
          queue: [],
          queueBytes: 0,
          queueSize: 0,
          reads: [],
          source: source || {},
          started: false,
          status: "readable",
        };
      this.#state = state;
      state.controller = bytes ? new ReadableByteStreamController(byobToken, stream) : {
        get desiredSize() { return desiredSize(state); },
        enqueue(value) {
          if (state.status !== "readable" || state.closeRequested)
            throw new TypeError("stream is not readable");
          const bytes = chunkBytes(value);
          if (state.reads.length) {
            const read = shift(state.reads);
            read.resolve({ done: false, value });
            requestReadableStreamPull(stream);
            return;
          }
          let chunkSize = 1;
          if (size !== undefined) {
            try {
              chunkSize = Number(size(value));
              if (!(chunkSize >= 0) || chunkSize === Infinity)
                throw new RangeError("invalid chunk size");
            } catch (reason) {
              failReadableStream(stream, reason);
              throw reason;
            }
          }
          if (!queueFits(state.queueBytes, bytes,
              largeStreamEndpoints.has(state.source)
                ? compressionByteLimit : streamByteLimit)) {
            const error = new RangeError("stream queue exceeds available memory");
            failReadableStream(stream, error);
            throw error;
          }
          push(state.queue, { value, bytes, size: chunkSize });
          state.queueBytes += bytes;
          state.queueSize += chunkSize;
          requestReadableStreamPull(stream);
        },
        close() { closeController(stream); },
        error(reason) {
          failReadableStream(stream, reason);
        },
      };
      const started = typeof state.source.start === "function"
        ? state.source.start(state.controller) : undefined;
      promiseThen(
        Promise.resolve(started),
        () => {
          state.started = true;
          requestReadableStreamPull(this);
        },
        (reason) => failReadableStream(this, reason),
      );
    }
    get locked() {
      return readableState(this).locked;
    }
    pipeThrough(transform, options) {
      const readable = transform?.readable, writable = transform?.writable;
      readableState(readable);
      const config = validatePipe(this, writable, options);
      promiseThen(pipeStream(this, writable, config), undefined, () => {});
      return readable;
    }
    async pipeTo(destination, options = undefined) {
      if (!(destination instanceof WritableStream))
        throw new TypeError("Failed to execute 'pipeTo' on 'ReadableStream': "
          + "parameter 1 is not of type 'WritableStream'.");
      return pipeStream(this, destination, validatePipe(this, destination, options));
    }
    getReader(options = {}) {
      const mode = options?.mode;
      if (mode === "byob") return new ReadableStreamBYOBReader(this);
      if (mode !== undefined) throw new TypeError("Invalid reader mode");
      return new ReadableStreamDefaultReader(this);
    }
    cancel(reason) {
      if (this.locked)
        return Promise.reject(new TypeError("stream is locked"));
      return cancelReadableStream(this, reason);
    }
    tee(cloneByteChunks = false) {
      if (this.locked) throw new TypeError("stream is locked");
      const type = readableState(this).bytes ? "bytes" : undefined;
      let reader = new ReadableStreamDefaultReader(this), byob = false;
      let left,
        right,
        leftCanceled = false,
        rightCanceled = false,
        leftReason,
        rightReason,
        reading = null,
        finished = false,
        cancelPromise = null,
        cancelResolve = null,
        cancelReject = null;
      const cancellation = () => {
          if (!cancelPromise)
            cancelPromise = new Promise((resolve, reject) => {
              cancelResolve = resolve;
              cancelReject = reject;
            });
          return cancelPromise;
        },
        release = () => {
          if (finished) return;
          finished = true;
          try {
            reader.releaseLock();
          } catch (_) {}
        },
        settleCancellation = (reason, rejected = false) => {
          if (!cancelPromise) return;
          if (rejected) cancelReject(reason);
          else cancelResolve(reason);
          cancelPromise = null;
          cancelResolve = null;
          cancelReject = null;
        },
        cancelSource = () => {
          const pending = cancellation();
          promiseThen(
            Promise.resolve(reader.cancel([leftReason, rightReason])),
            (value) => {
              release();
              settleCancellation(value);
            },
            (reason) => {
              release();
              settleCancellation(reason, true);
            },
          );
          return pending;
        },
        fail = (reason) => {
          if (finished) return;
          if (!leftCanceled) left.error(reason);
          if (!rightCanceled) right.error(reason);
          release();
          settleCancellation(undefined);
        },
        watch = owner => promiseThen(owner.closed, undefined, reason => {
          // Switching reader modes releases the old lock, not the source.
          if (owner === reader) fail(reason);
        }),
        pump = controller => {
          if (finished || (leftCanceled && rightCanceled))
            return Promise.resolve();
          if (reading) return reading;
          // Preserve queued chunks. For a live pull, give byte producers a
          // request when the branch is using BYOB. Don't lend the branch's
          // own buffer: the branch can be cancelled while the pull is pending.
          const request = type && !readableState(this).queue.length && controller.byobRequest;
          if (!!request !== byob) {
            reader.releaseLock();
            byob = !!request;
            reader = byob ? new ReadableStreamBYOBReader(this)
              : new ReadableStreamDefaultReader(this);
            watch(reader);
          }
          const viewSize = request ? viewInfo(request.view)[2] : 0;
          const operation = promiseThen(
            request
              ? reader.read(new Uint8Array(mathMin(viewSize, streamByteLimit)))
              : reader.read(),
            (result) => {
              // Cancelling the source completes a pending read immediately.
              // Only the underlying cancel promise can settle both branches.
              if (finished || (leftCanceled && rightCanceled)) return;
              if (result.done) {
                if (!leftCanceled) {
                  try { left.close(); } catch (_) {}
                }
                if (!rightCanceled) {
                  try { right.close(); } catch (_) {}
                }
                release();
                settleCancellation(undefined);
              } else {
                const second = !rightCanceled && !leftCanceled && (type || cloneByteChunks)
                  && result.value instanceof Uint8Array ? u8Slice(result.value) : result.value;
                if (!leftCanceled) {
                  try { left.enqueue(result.value); } catch (_) {}
                }
                if (!rightCanceled) {
                  try { right.enqueue(second); } catch (_) {}
                }
              }
            },
          );
          reading = promiseThen(
            operation,
            (value) => {
              reading = null;
              return value;
            },
            (reason) => {
              reading = null;
              fail(reason);
              throw reason;
            },
          );
          return reading;
        };
      const branches = [
        new ReadableStream({
          type,
          start(controller) {
            left = controller;
          },
          pull: pump,
          cancel(reason) {
            leftCanceled = true;
            leftReason = reason;
            return rightCanceled ? cancelSource() : cancellation();
          },
        }),
        new ReadableStream({
          type,
          start(controller) {
            right = controller;
          },
          pull: pump,
          cancel(reason) {
            rightCanceled = true;
            rightReason = reason;
            return leftCanceled ? cancelSource() : cancellation();
          },
        }),
      ];
      /* Neither branch may be pulling when the source errors. Forward that
         error immediately, clearing queued chunks in both branches. */
      watch(reader);
      return branches;
    }
    values(options = {}) {
      const preventCancel = !!options?.preventCancel;
      const reader = this.getReader();
      let finished = false, pending = 0, chain = Promise.resolve();
      const enqueue = (returning, value) => {
        if (pending >= streamQueueLimit)
          return Promise.reject(new RangeError("pending iterator limit exceeded"));
        pending++;
        const operation = promiseThen(chain, async () => {
          if (finished) return { done: true, value: returning ? value : undefined };
          if (returning) {
            finished = true;
            let cancellation;
            try {
              cancellation = preventCancel ? undefined : reader.cancel(value);
            } finally {
              /* Cancel closes the source synchronously; its cleanup promise
                 must not keep the reader lock until external work completes. */
              reader.releaseLock();
            }
            await cancellation;
            return { done: true, value };
          }
          try {
            const result = await reader.read();
            if (result.done) {
              finished = true;
              reader.releaseLock();
            }
            return result;
          } catch (error) {
            finished = true;
            reader.releaseLock();
            throw error;
          }
        });
        chain = promiseThen(operation, () => { pending--; }, () => { pending--; });
        return operation;
      };
      return {
        next() {
          return enqueue(false);
        },
        return(value) {
          return enqueue(true, value);
        },
        [Symbol.asyncIterator]() {
          return this;
        },
      };
    }
    [Symbol.asyncIterator]() {
      return this.values();
    }
  }
  function validatePipe(source, destination, options) {
    if (!(destination instanceof WritableStream))
      throw new TypeError("invalid destination");
    const signal = options?.signal;
    if (signal !== undefined && !(signal instanceof AbortSignal))
      throw new TypeError("invalid abort signal");
    const result = {
      signal, preventClose: !!options?.preventClose,
      preventAbort: !!options?.preventAbort, preventCancel: !!options?.preventCancel,
    };
    if (readableState(source).locked || destination.locked)
      throw new TypeError("stream is locked");
    return result;
  }
  async function pipeStream(source, destination, config) {
    const {signal, preventClose, preventAbort, preventCancel} = config;
    const writer = new WritableStreamDefaultWriter(destination);
    let reader;
    try {
      reader = new ReadableStreamDefaultReader(source);
    } catch (error) {
      writer.releaseLock();
      throw error;
    }
    let abortListener = null, failure = null, rejectRead = null,
      finishing = false;
    const stop = (error) => {
      if (finishing || failure) return;
      failure = { error };
      if (rejectRead) {
        const reject = rejectRead;
        rejectRead = null;
        reject(error);
      }
    };
    /* One subscription per endpoint, not a growing Promise.race chain
       attached to the same pending terminal promise for every chunk. */
    promiseThen(writer.closed,
      () => stop(new TypeError("destination closed before source")), stop);
    promiseThen(reader.closed, undefined, stop);
    if (signal) {
      abortListener = () => stop(signal.reason);
      globalThis.__tilefinchAddAbortAlgorithm(signal, abortListener);
    }
    try {
      /* Check terminal endpoints before asking the source for a chunk:
         the first read can itself close the source, losing the cancel. */
      const state = readableState(source);
      if (state.status === "errored") throw state.error;
      if (destination._state === "errored" || destination._state === "erroring")
        throw destination._storedError;
      if (state.status === "closed") {
        finishing = true;
        if (!preventClose && destination._state !== "closed")
          await (destination._state === "closing"
            ? destination._closePromise : writer.close());
        return;
      }
      if (destination._state === "closed" || destination._state === "closing")
        throw new TypeError("destination closed before source");
      for (;;) {
        if (signal?.aborted) stop(signal.reason);
        if (failure) throw failure.error;
        const { done, value } = await new Promise((resolve, reject) => {
          rejectRead = reject;
          promiseThen(reader.read(), resolve, reject);
        });
        rejectRead = null;
        if (failure) throw failure.error;
        if (done) break;
        await new Promise((resolve, reject) => {
          rejectRead = reject;
          promiseThen(writer.write(value), resolve, reject);
        });
        rejectRead = null;
        if (failure) throw failure.error;
      }
      finishing = true;
      if (!preventClose) await writer.close();
    } catch (error) {
      finishing = true;
      /* A failed abort must not skip the other endpoint's cancellation, and
         only live endpoints are aborted/cancelled; if a cleanup action
         rejects, surface that rejection (Streams Standard shutdownWithAction). */
      const actions = [], act = (action) => {
        /* They are awaited in turn: one failing early is not unhandled. */
        const done = promiseThen(Promise.resolve(), action);
        promiseThen(done, undefined, () => {});
        push(actions, done);
      };
      if (!preventAbort &&
          destination._state !== "closed" &&
          destination._state !== "errored")
        act(() => writer.abort(error));
      if (!preventCancel && readableState(source).status === "readable")
        act(() => reader.cancel(error));
      let cleanupError, hasCleanupError = false;
      for (let i = 0; i < actions.length; i++) {
        try { await actions[i]; }
        catch (thrown) {
          if (!hasCleanupError) {
            cleanupError = thrown;
            hasCleanupError = true;
          }
        }
      }
      throw hasCleanupError ? cleanupError : error;
    } finally {
      rejectRead = null;
      if (abortListener)
        globalThis.__tilefinchRemoveAbortAlgorithm(signal, abortListener);
      reader.releaseLock();
      writer.releaseLock();
    }
  }
  const updateWriterReady = (writer, pressure) => {
    if (!writer) return;
    if (pressure && !writer._resolveReady) {
      writer.ready = new Promise((resolve, reject) => {
        writer._resolveReady = resolve;
        writer._rejectReady = reject;
      });
      promiseThen(writer.ready, undefined, () => {});
    } else if (!pressure && writer._resolveReady) {
      writer._resolveReady();
      writer._resolveReady = writer._rejectReady = null;
    }
  };
  const failWriterReady = (writer, reason) => {
    if (!writer) return;
    if (writer._rejectReady) {
      writer._rejectReady(reason);
      writer._resolveReady = writer._rejectReady = null;
    } else writer.ready = handledRejection(reason);
  };
  class WritableStreamDefaultWriter {
    constructor(stream) {
      if (!(stream instanceof WritableStream))
        throw new TypeError("invalid writable stream");
      if (stream.locked) throw new TypeError("stream is locked");
      initializeStreamOwner(this, stream._state, stream._storedError);
      this._resolveReady = this._rejectReady = null;
      this.ready = Promise.resolve();
      if (stream._state === "errored" || stream._state === "erroring")
        failWriterReady(this, stream._storedError);
      else updateWriterReady(this, stream._backpressure());
      this._stream = stream;
      stream._writer = this;
      stream.locked = true;
    }
    get desiredSize() {
      const stream = this._stream;
      if (!stream) throw new TypeError("writer has no stream");
      if (stream._state === "errored" || stream._state === "erroring") return null;
      if (stream._state === "closed") return 0;
      return stream._highWaterMark - stream._queueSize;
    }
    write(value) {
      if (!this._stream)
        return Promise.reject(new TypeError("writer has no stream"));
      return this._stream._write(value);
    }
    close() {
      if (!this._stream)
        return Promise.reject(new TypeError("writer has no stream"));
      return this._stream._close();
    }
    abort(reason) {
      if (!this._stream)
        return Promise.reject(new TypeError("writer has no stream"));
      return this._stream._abort(reason);
    }
    releaseLock() {
      if (!this._stream) return;
      const error = new TypeError("writer lock released");
      releaseStreamOwner(this, error);
      failWriterReady(this, error);
      this._stream._writer = null;
      this._stream.locked = false;
      this._stream = null;
    }
  }
  const writableControllerToken = {};
  let notifyWritableAbort;
  class WritableStreamDefaultController {
    #stream;
    #abort;
    #aborted = false;
    #reason;
    constructor(token, stream) {
      if (token !== writableControllerToken) throw new TypeError("Illegal constructor");
      this.#stream = stream;
    }
    error(reason) {
      this.#stream._fail(reason);
    }
    get signal() {
      if (!this.#abort) {
        this.#abort = new AbortController();
        if (this.#aborted) abortController(this.#abort, this.#reason);
      }
      return controllerSignal(this.#abort);
    }
    static {
      notifyWritableAbort = (controller, reason) => {
        controller.#aborted = true;
        controller.#reason = reason;
        if (controller.#abort) abortController(controller.#abort, reason);
      };
    }
  }
  class WritableStream {
    constructor(sink = {}, strategy = {}) {
      validateCallbacks(sink ?? {}, ["start", "write", "close", "abort"]);
      strategy ??= {};
      const mark = strategy.highWaterMark === undefined ? 1
          : Number(strategy.highWaterMark),
        size = strategy.size;
      if (Number.isNaN(mark) || mark < 0)
        throw new RangeError("invalid highWaterMark");
      if (size !== undefined && typeof size !== "function")
        throw new TypeError("strategy size must be a function");
      this._sink = sink || {};
      this._state = "writable";
      this._storedError = undefined;
      this._abortPromise = null;
      this._closeStarted = false;
      this._queuedBytes = 0;
      this._queuedWrites = 0;
      this._queueSize = 0;
      this._highWaterMark = mark;
      this._size = size;
      this._chain = Promise.resolve();
      this.locked = false;
      this._writer = null;
      this._controller = new WritableStreamDefaultController(writableControllerToken, this);
      if (typeof this._sink.start === "function")
        this._chain = promiseThen(
          Promise.resolve(this._sink.start(this._controller)),
          undefined, (reason) => this._fail(reason),
        );
    }
    _backpressure() {
      return this._state === "writable" &&
        this._highWaterMark - this._queueSize <= 0;
    }
    _fail(reason) {
      if (this._state === "writable" || this._state === "closing") {
        this._storedError = reason;
        this._state = "errored";
        failWriterReady(this._writer, reason);
        finishStreamOwner(this._writer, reason, true);
      } else if (this._state === "erroring" && this._closeStarted) {
        this._state = "errored";
        finishStreamOwner(this._writer, this._storedError, true);
      }
    }
    _write(value, byteCharge = undefined) {
      let size = 1;
      if (this._size) {
        try {
          const measure = this._size;
          size = Number(measure(value));
          if (!Number.isFinite(size) || size < 0)
            throw new RangeError("invalid chunk size");
        } catch (reason) {
          this._fail(reason);
          return Promise.reject(reason);
        }
      }
      if (this._state === "errored" || this._state === "erroring")
        return Promise.reject(this._storedError);
      if (this._state !== "writable")
        return Promise.reject(new TypeError("stream is not writable"));
      const retained = chunkBytes(value),
        bytes = byteCharge === undefined ? retained : Math.max(retained, byteCharge >>> 0);
      if (!queueFits(this._queuedBytes, bytes,
          largeStreamEndpoints.has(this._sink)
            ? compressionByteLimit : streamByteLimit))
        return Promise.reject(
          new RangeError("write queue exceeds available memory"));
      this._queuedBytes += bytes;
      this._queueSize += size;
      this._queuedWrites++;
      updateWriterReady(this._writer, this._backpressure());
      const retire = () => {
        this._queuedBytes -= bytes;
        this._queueSize = --this._queuedWrites
          ? Math.max(0, this._queueSize - size) : 0;
      };
      const operation = promiseThen(this._chain, () => {
        if (this._state === "errored" || this._state === "erroring")
          throw this._storedError;
        return typeof this._sink.write === "function"
          ? this._sink.write(value, this._controller)
          : undefined;
      });
      this._chain = promiseThen(
        operation,
        () => {
          retire();
          if (this._state === "writable")
            updateWriterReady(this._writer, this._backpressure());
        },
        (reason) => {
          retire();
          this._fail(reason);
        },
      );
      return operation;
    }
    _close() {
      if (this._state === "errored" || this._state === "erroring")
        return Promise.reject(this._storedError);
      if (this._state !== "writable")
        return Promise.reject(new TypeError("stream is not writable"));
      this._state = "closing";
      updateWriterReady(this._writer, false);
      const operation = promiseThen(this._chain, () => {
        if (this._state === "errored" || this._state === "erroring")
          throw this._storedError;
        this._closeStarted = true;
        return typeof this._sink.close === "function"
          ? this._sink.close()
          : undefined;
      });
      this._chain = promiseThen(
        operation,
        () => {
          this._state = "closed";
          this._storedError = undefined;
          finishStreamOwner(this._writer);
        },
        (reason) => {
          this._closeFailure = reason;
          this._fail(reason);
        },
      );
      this._closePromise = operation;
      return operation;
    }
    _abort(reason) {
      if (this._state === "closed" || this._state === "errored")
        return Promise.resolve();
      if (this._state === "erroring") return this._abortPromise;
      this._state = "erroring";
      this._storedError = reason;
      failWriterReady(this._writer, reason);
      /* The chain owns accepted operations until they retire. Queued work
         checks erroring before entering the sink; an in-flight close wins
         over abort, but an in-flight write must finish before sink cleanup. */
      this._abortPromise = promiseThen(
        promiseThen(this._chain, () => {
          if (this._state === "closed") return;
          if (this._closeStarted) throw this._closeFailure;
          this._state = "errored";
          return typeof this._sink.abort === "function"
            ? this._sink.abort(reason) : undefined;
        }),
        () => {
          if (this._state !== "closed")
            finishStreamOwner(this._writer, this._storedError, true);
        },
        (error) => {
          finishStreamOwner(this._writer, this._storedError, true);
          throw error;
        },
      );
      notifyWritableAbort(this._controller, reason);
      return this._abortPromise;
    }
    getWriter() {
      return new WritableStreamDefaultWriter(this);
    }
    abort(reason) {
      if (this.locked)
        return Promise.reject(new TypeError("stream is locked"));
      return this._abort(reason);
    }
    close() {
      if (this.locked)
        return Promise.reject(new TypeError("stream is locked"));
      return this._close();
    }
  }
  class TransformStream {
    constructor(transformer = {}, writableStrategy = {}, readableStrategy = {}) {
      transformer ??= {};
      readableStrategy ??= {};
      validateCallbacks(transformer, ["start", "transform", "flush", "cancel"]);
      let readableController, writableController, requestDemand, stopped = false,
        stopReason, resolveStart, rejectStart, flushing = false;
      const started = new Promise((resolve, reject) => {
        resolveStart = resolve;
        rejectStart = reject;
      });
      const wakeWriter = () => {
        const wake = requestDemand;
        requestDemand = null;
        if (wake) wake();
      };
      const failTransform = (reason) => {
        if (stopped) return;
        stopped = true;
        stopReason = reason;
        readableController.error(reason);
        writableController.error(reason);
        wakeWriter();
      };
      const controller = {
        get desiredSize() { return readableController.desiredSize; },
        enqueue(value) { readableController.enqueue(value); },
        error: failTransform,
        /* Queued chunks stay readable: the readable side closes if it
           still can, only the writable side errors (not while its close
           runs flush), and a repeat is a no-op (Streams Standard
           TransformStreamDefaultControllerTerminate). */
        terminate() {
          const state = readableState(readable);
          if (state.status === "readable" && !state.closeRequested)
            readableController.close();
          if (stopped) return;
          stopped = true;
          stopReason = new TypeError("transform terminated");
          if (!flushing) writableController.error(stopReason);
          wakeWriter();
        },
      };
      const source = {
        start(readable) {
          readableController = readable;
          return started;
        },
        pull: wakeWriter,
        cancel(reason) {
          failTransform(reason);
          if (typeof transformer.cancel === "function")
            return transformer.cancel(reason);
        },
      }, sink = {
        start(writable) {
          writableController = writable;
          const signal = writable.signal;
          globalThis.__tilefinchAddAbortAlgorithm(signal, () =>
            failTransform(signal.reason));
          return started;
        },
        async write(value) {
          const state = readableState(readable);
          if (!stopped && !state.reads.length && readableController.desiredSize <= 0)
            await new Promise(resolve => { requestDemand = resolve; });
          if (stopped) throw stopReason;
          let transformed;
          try {
            if (typeof transformer.transform !== "function") {
              readableController.enqueue(value);
              return;
            }
            transformed = transformer.transform(value, controller);
          } catch (reason) {
            failTransform(reason);
            throw reason;
          }
          return promiseThen(Promise.resolve(transformed), undefined, (reason) => {
            failTransform(reason);
            throw reason;
          });
        },
        close() {
          let flushed;
          flushing = true;
          try {
            flushed = typeof transformer.flush === "function"
              ? transformer.flush(controller)
              : undefined;
          } catch (reason) {
            failTransform(reason);
            return Promise.reject(reason);
          }
          return promiseThen(
            Promise.resolve(flushed),
            () => {
              const state = readableState(readable);
              if (state.status === "errored") throw state.error;
              if (state.status === "readable" && !state.closeRequested)
                readableController.close();
            },
            (reason) => {
              failTransform(reason);
              throw reason;
            },
          );
        },
        abort(reason) {
          failTransform(reason);
          if (typeof transformer.cancel === "function")
            return transformer.cancel(reason);
        },
      };
      if (largeStreamEndpoints.has(transformer)) {
        largeStreamEndpoints.add(source);
        largeStreamEndpoints.add(sink);
      }
      const readable = new ReadableStream(source, {
        highWaterMark: readableStrategy.highWaterMark ?? 0,
        size: readableStrategy.size,
      });
      this.readable = readable;
      this.writable = new WritableStream(sink, writableStrategy);
      try {
        resolveStart(typeof transformer.start === "function" ? transformer.start(controller) : undefined);
      } catch (reason) {
        rejectStart(reason);
        throw reason;
      }
    }
  }
  defineProperty(ReadableStream.prototype, Symbol.toStringTag, {
    __proto__: null,
    configurable: true,
    value: "ReadableStream",
  });
  globalThis.ReadableStream = ReadableStream;
  globalThis.ReadableStreamDefaultReader = ReadableStreamDefaultReader;
  globalThis.ReadableStreamBYOBReader = ReadableStreamBYOBReader;
  globalThis.ReadableStreamBYOBRequest = ReadableStreamBYOBRequest;
  globalThis.ReadableByteStreamController = ReadableByteStreamController;
  const consumeReadableByteStream = async (
    stream, limit = streamByteLimit, signal = null, release = false,
  ) => {
    if (!(stream instanceof ReadableStream))
      throw new TypeError("ReadableStream required");
    if (stream.locked || readableState(stream).disturbed)
      throw new TypeError("Body has already been consumed");
    if (signal) signal.throwIfAborted();
    const reader = stream.getReader(),
      chunks = [];
    let total = 0,
      aborted = false,
      abortAlgorithm = null;
    try {
      if (signal) {
        abortAlgorithm = () => {
          aborted = true;
          try { promiseThen(reader.cancel(signal.reason), undefined, () => {}); } catch (_) {}
        };
        globalThis.__tilefinchAddAbortAlgorithm(signal, abortAlgorithm);
      }
      for (;;) {
        const result = await reader.read();
        if (aborted) throw signal.reason;
        if (result.done) break;
        if (!(result.value instanceof Uint8Array))
          throw new TypeError("Body stream chunk must be a Uint8Array");
        if (result.value.byteLength > limit - total)
          throw new RangeError("Body exceeds bounded size");
        /* Append a byte-sequence snapshot; producers retain and may mutate
         * their Uint8Array after enqueueing it. */
        push(chunks, u8Slice(result.value));
        total += result.value.byteLength;
      }
    } finally {
      if (abortAlgorithm)
        globalThis.__tilefinchRemoveAbortAlgorithm(signal, abortAlgorithm);
      if (release) reader.releaseLock();
    }
    const bytes = new Uint8Array(total);
    let offset = 0;
    for (let i = 0; i < chunks.length; i++) {
      u8Set(bytes, chunks[i], offset);
      offset += chunks[i].byteLength;
    }
    return bytes;
  },
    consumeBufferedReadableByteStream = (stream, limit = streamByteLimit) => {
      const state = readableState(stream);
      if (state.locked || state.disturbed)
        throw new TypeError("Body has already been consumed");
      if (state.status === "errored") throw state.error;
      /* A close-requested queue is a complete buffered body, but its public
         closed notification must wait until this consumption drains it. */
      if (state.status !== "closed" && !state.closeRequested) return null;
      let total = 0;
      for (let i = 0; i < state.queue.length; i++) {
        const entry = state.queue[i];
        if (!(entry.value instanceof Uint8Array))
          throw new TypeError("Body stream chunk must be a Uint8Array");
        if (entry.value.byteLength > limit - total)
          throw new RangeError("Body exceeds bounded size");
        total += entry.value.byteLength;
      }
      const bytes = new Uint8Array(total);
      let offset = 0;
      for (let i = 0; i < state.queue.length; i++) {
        const entry = state.queue[i];
        u8Set(bytes, entry.value, offset);
        offset += entry.value.byteLength;
      }
      state.queue.length = 0;
      state.queueBytes = 0;
      state.queueSize = 0;
      state.disturbed = true;
      closeReadableStream(stream);
      return bytes;
    };
  const streamGlobals = [
    ["__tilefinchReadableStreamDisturbed", (stream, checkOnly) =>
      checkOnly ? isReadableStream(stream) : readableState(stream).disturbed],
    ["__tilefinchMarkReadableStreamDisturbed", (stream) => {
      readableState(stream).disturbed = true;
      return true;
    }],
    ["__tilefinchConsumeReadableByteStream", consumeReadableByteStream],
    ["__tilefinchConsumeBufferedReadableByteStream",
      consumeBufferedReadableByteStream],
  ];
  for (let i = 0; i < streamGlobals.length; i++) {
    defineProperty(globalThis, streamGlobals[i][0], {
      __proto__: null,
      configurable: false,
      enumerable: false,
      writable: false,
      value: streamGlobals[i][1],
    });
  }
  globalThis.WritableStream = WritableStream;
  globalThis.WritableStreamDefaultController = WritableStreamDefaultController;
  globalThis.WritableStreamDefaultWriter = WritableStreamDefaultWriter;
  globalThis.TransformStream = TransformStream;
  globalThis.TextEncoderStream = class TextEncoderStream extends TransformStream {
    constructor() {
      const encoder = new TextEncoder();
      let lead = "";
      super({
        transform(value, controller) {
          let input = String(value);
          if (!input.length) return;
          if (lead) {
            const first = input.charCodeAt(0);
            if (first >= 0xdc00 && first <= 0xdfff) {
              input = lead + input;
              lead = "";
            } else {
              input = "\uFFFD" + input;
              lead = "";
            }
          }
          const last = input.charCodeAt(input.length - 1);
          if (last >= 0xd800 && last <= 0xdbff) {
            lead = input.slice(-1);
            input = input.slice(0, -1);
          }
          if (!input.length) return;
          const bytes = encoder.encode(input);
          if (bytes.byteLength) controller.enqueue(bytes);
        },
        flush(controller) {
          if (lead) {
            lead = "";
            controller.enqueue(encoder.encode("\uFFFD"));
          }
        },
      });
      this.encoding = "utf-8";
    }
  };
  globalThis.TextDecoderStream = class TextDecoderStream extends TransformStream {
    constructor(label = "utf-8", options = {}) {
      const decoder = new TextDecoder(label, options);
      super({
        transform(value, controller) {
          const text = decoder.decode(value, { stream: true });
          if (text) controller.enqueue(text);
        },
        flush(controller) {
          const tail = decoder.decode();
          if (tail) controller.enqueue(tail);
        },
      });
      this.encoding = decoder.encoding;
      this.fatal = decoder.fatal;
      this.ignoreBOM = decoder.ignoreBOM;
    }
  };
  const compressionChunk = (value) => {
      let source;
      if (value instanceof ArrayBuffer) {
        source = new Uint8Array(value);
      } else if (ArrayBuffer.isView(value)) {
        source = new Uint8Array(
          value.buffer, value.byteOffset, value.byteLength);
      } else {
        throw new TypeError("compression input must be a BufferSource");
      }
      const copy = new Uint8Array(source.byteLength);
      copy.set(source);
      return copy;
    },
    compressionFormat = (value) => {
      const format = String(value);
      if (format !== "deflate" && format !== "deflate-raw" &&
          format !== "gzip")
        throw new TypeError("unsupported compression format");
      return format;
    },
    compressionTransform = (format, decompress) => {
      const chunks = [];
      let bytes = 0;
      const clear = () => {
          chunks.length = 0;
          bytes = 0;
        },
        transformer = {
          transform(value) {
            const chunk = compressionChunk(value);
            if (!queueFits(bytes, chunk.byteLength, compressionByteLimit)) {
              clear();
              throw new RangeError("compression input exceeds stream byte limit");
            }
            push(chunks, chunk);
            bytes += chunk.byteLength;
          },
          flush(controller) {
            let input;
            try {
              if (chunks.length === 1) {
                input = chunks[0];
              } else {
                input = new Uint8Array(bytes);
                let offset = 0;
                for (let i = 0; i < chunks.length; i++) {
                  u8Set(input, chunks[i], offset);
                  offset += chunks[i].byteLength;
                }
              }
            } finally {
              clear();
            }
            const output = compressionNative(decompress ? 1 : 0, format, input);
            controller.enqueue(new Uint8Array(output));
          },
          cancel: clear,
        };
      largeStreamEndpoints.add(transformer);
      /* The whole-input codec emits only at flush. Allow it to
         accept input before there is any output consumers could read. */
      return new TransformStream(transformer, undefined, { highWaterMark: 1 });
    };
  class CompressionStream {
    #transform;
    constructor(format) {
      if (typeof compressionNative !== "function")
        throw new TypeError("CompressionStream is unavailable");
      const transform = compressionTransform(
        compressionFormat(format), false);
      this.#transform = transform;
    }
    get readable() {
      return this.#transform.readable;
    }
    get writable() {
      return this.#transform.writable;
    }
  }
  class DecompressionStream {
    #transform;
    constructor(format) {
      if (typeof compressionNative !== "function")
        throw new TypeError("DecompressionStream is unavailable");
      const transform = compressionTransform(
        compressionFormat(format), true);
      this.#transform = transform;
    }
    get readable() {
      return this.#transform.readable;
    }
    get writable() {
      return this.#transform.writable;
    }
  }
  defineProperty(CompressionStream.prototype, Symbol.toStringTag, {
    __proto__: null,
    configurable: true,
    value: "CompressionStream",
  });
  defineProperty(DecompressionStream.prototype, Symbol.toStringTag, {
    __proto__: null,
    configurable: true,
    value: "DecompressionStream",
  });
  if (typeof compressionNative === "function") {
    globalThis.CompressionStream = CompressionStream;
    globalThis.DecompressionStream = DecompressionStream;
  }
  /* This module is lazy and therefore runs after hardening.js has taken its
     eager-interface snapshot. Mark each standards-visible interface here so
     function reflection matches native browser interfaces without forcing the
     Streams module into every page realm during startup. */
  const markNative = globalThis.__tilefinchMarkNativeFunction;
  const nativeStreamConstructors = [
    ReadableStream,
    ReadableStreamDefaultReader,
    ReadableStreamBYOBReader,
    ReadableStreamBYOBRequest,
    ReadableByteStreamController,
    WritableStream,
    WritableStreamDefaultWriter,
    TransformStream,
    globalThis.TextEncoderStream,
    globalThis.TextDecoderStream,
  ];
  if (typeof compressionNative === "function")
    push(nativeStreamConstructors, CompressionStream, DecompressionStream);
  for (let i = 0; i < nativeStreamConstructors.length; i++) {
    const constructor = nativeStreamConstructors[i];
    markNative(constructor);
    const protoKeys = ownKeys(constructor.prototype);
    for (let j = 0; j < protoKeys.length; j++) {
      const descriptor = getOwnPropertyDescriptor(
        constructor.prototype,
        protoKeys[j],
      );
      markNative(descriptor?.value);
      markNative(descriptor?.get);
      markNative(descriptor?.set);
    }
  }
})();
