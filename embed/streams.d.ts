/// <reference path="./bridge.d.ts" />
/** Available only on app documents with at least one registered source. */
interface TilefinchBridge {
    stream?(name: string, options?: {signal?: AbortSignal; timeoutMs?: number}):
        AsyncIterableIterator<ArrayBuffer>;
}
