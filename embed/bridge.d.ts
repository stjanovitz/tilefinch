/** Available only in a trusted, explicitly loaded application document. */
type TilefinchJSON = null | boolean | number | string | TilefinchJSON[] |
    { [key: string]: TilefinchJSON };
type TilefinchValue = TilefinchJSON | ArrayBuffer;
interface TilefinchBridge {
    surface(name: string, canvas: HTMLCanvasElement): () => void;
    readonly version: 1;
    /** Managed applications only. */
    ready?(): void;
    fail?(): void;
    supports(method: string): boolean;
    invoke<T extends TilefinchValue = TilefinchValue>(
        method: string, argument?: TilefinchValue | ArrayBufferView,
        options?: { signal?: AbortSignal; timeoutMs?: number }
    ): Promise<T>;
    on<T extends TilefinchValue = TilefinchValue>(event: string, handler: (value: T) => void): () => void;
    watch<T extends TilefinchValue = TilefinchValue>(topic: string, handler: (value: T) => void): () => void;
}
interface Window { readonly tilefinch?: TilefinchBridge; }
