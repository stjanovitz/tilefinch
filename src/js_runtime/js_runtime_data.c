/* Data natives: text encoding and decoding, Web Crypto, structured-clone
   helpers, compression streams, OPFS, subresource integrity, base64 and
   matchMedia.
   Part of the js_runtime owner (src/js_runtime/js_runtime_private.h). */

#include "js_runtime/js_runtime_private.h"
#include "data_url.h"

static bool fill_secure_random(uint8_t *data, size_t length)
{
    return tilefinch_platform_secure_random(data, length);
}

/* Complete buffered text bodies should not pay one interpreted iteration per
   byte. Malformed input stays in the JavaScript decoder because it implements
   the Encoding Standard's exact replacement behavior; this seam only accepts
   a wholly valid UTF-8 sequence (tilefinch_utf8_valid). */
JSValue js_rt_utf8_decode_valid(JSContext *context,
                                    JSValueConst this_value,
                                    int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1)
        return JS_ThrowTypeError(context, "UTF-8 byte array required");
    size_t offset = 0u, length = 0u, bytes_per_element = 0u;
    JSValue buffer = JS_GetTypedArrayBuffer(
        context, argv[0], &offset, &length, &bytes_per_element);
    if (JS_IsException(buffer)) return buffer;
    size_t buffer_length = 0u;
    uint8_t *bytes = JS_GetArrayBuffer(context, &buffer_length, buffer);
    if ((bytes == NULL && buffer_length != 0u) || bytes_per_element != 1u
        || offset > buffer_length || length > buffer_length - offset) {
        JS_FreeValue(context, buffer);
        return JS_ThrowTypeError(context, "UTF-8 byte array required");
    }
    /* Keep this aligned with the buffered text decoder bound in platform.js
       and JS_FETCH_MAXIMUM_BYTES. Responses admitted by fetch/XHR must not
       fall back to one interpreted concatenation per byte merely because
       they are larger than the former 256 KiB helper ceiling. */
    if (length > 1024u * 1024u) {
        JS_FreeValue(context, buffer);
        return JS_NULL;
    }
    bytes = bytes == NULL ? NULL : bytes + offset;
    if (!tilefinch_utf8_valid(bytes, length)) {
        JS_FreeValue(context, buffer);
        return JS_NULL;
    }
    bool strip_bom = argc > 1 && JS_ToBool(context, argv[1]) > 0;
    if (strip_bom && length >= 3u && bytes[0] == 0xefu
        && bytes[1] == 0xbbu && bytes[2] == 0xbfu) {
        bytes += 3u;
        length -= 3u;
    }
    JSValue result = JS_NewStringLen(
        context, (const char *) (bytes == NULL ? (uint8_t *) "" : bytes),
        length);
    JS_FreeValue(context, buffer);
    return result;
}

/* TextDecoder's other encodings come from the Encoding Standard tables the
   document parser decodes with (text_encoding.c). The single-byte ones are
   stateless, so a streamed decode needs no carried state. */
static bool js_text_decoder_single_byte(TilefinchEncoding encoding)
{
    return (encoding >= TILEFINCH_ENCODING_IBM866
            && encoding <= TILEFINCH_ENCODING_X_MAC_CYRILLIC)
        || encoding == TILEFINCH_ENCODING_X_USER_DEFINED;
}

static bool js_text_decoder_utf16(TilefinchEncoding encoding)
{
    return encoding == TILEFINCH_ENCODING_UTF16LE
        || encoding == TILEFINCH_ENCODING_UTF16BE;
}

/* True when `bytes` are whole UTF-16 code units with every surrogate
   paired: what fatal UTF-16 decoding accepts. */
static bool js_utf16_well_formed(const unsigned char *bytes, size_t length,
                                 bool big_endian)
{
    if ((length & 1u) != 0u) return false;
    unsigned high = big_endian ? 0u : 1u;
    for (size_t at = 0; at < length; at += 2u) {
        unsigned unit = (unsigned) bytes[at + high] << 8
            | bytes[at + (high ^ 1u)];
        if (unit < 0xd800u || unit > 0xdfffu) continue;
        if (unit > 0xdbffu || at + 2u >= length) return false;
        unsigned next = (unsigned) bytes[at + 2u + high] << 8
            | bytes[at + 2u + (high ^ 1u)];
        if (next < 0xdc00u || next > 0xdfffu) return false;
        at += 2u;
    }
    return true;
}

static TilefinchEncoding js_text_decoder_encoding(JSContext *context,
                                                  JSValueConst label)
{
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, label);
    if (text == NULL) return TILEFINCH_ENCODING_NONE;
    TilefinchEncoding encoding = tilefinch_encoding_for_label(text, length);
    JS_FreeCString(context, text);
    return encoding;
}

/* __tilefinchEncodingName(label): the name of the encoding `label` names,
   when TextDecoder can decode it (UTF-8, which the bootstrap decodes,
   UTF-16LE/BE or a single-byte encoding); otherwise null. */
JSValue js_rt_encoding_name(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_NULL;
    TilefinchEncoding encoding = js_text_decoder_encoding(context, argv[0]);
    if (encoding != TILEFINCH_ENCODING_UTF8
        && !js_text_decoder_single_byte(encoding)
        && !js_text_decoder_utf16(encoding)) return JS_NULL;
    return JS_NewString(context, tilefinch_encoding_name(encoding));
}

/* __tilefinchDecodeBytes(name, bytes, fatal): `bytes` (a Uint8Array)
   decoded completely with a single-byte encoding or UTF-16LE/BE (the
   bootstrap strips the BOM and carries streamed partial units); null when
   fatal and a byte has no mapping (none of the single-byte tables maps a
   byte to U+FFFD) or a UTF-16 surrogate or unit is incomplete. */
JSValue js_rt_decode_bytes(JSContext *context,
                               JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 3) return JS_ThrowTypeError(context, "byte array required");
    TilefinchEncoding encoding = js_text_decoder_encoding(context, argv[0]);
    int fatal = JS_ToBool(context, argv[2]);
    bool utf16 = js_text_decoder_utf16(encoding);
    if ((!utf16 && !js_text_decoder_single_byte(encoding)) || fatal < 0)
        return JS_ThrowRangeError(context, "unsupported encoding");
    size_t offset = 0u, length = 0u, bytes_per_element = 0u;
    JSValue buffer = JS_GetTypedArrayBuffer(
        context, argv[1], &offset, &length, &bytes_per_element);
    if (JS_IsException(buffer)) return buffer;
    size_t buffer_length = 0u;
    uint8_t *bytes = JS_GetArrayBuffer(context, &buffer_length, buffer);
    if ((bytes == NULL && buffer_length != 0u) || bytes_per_element != 1u
        || offset > buffer_length || length > buffer_length - offset
        || length > 1024u * 1024u) {
        JS_FreeValue(context, buffer);
        return JS_ThrowTypeError(context, "byte array required");
    }
    const unsigned char *input = bytes == NULL ? NULL : bytes + offset;
    if (fatal && utf16
        && !js_utf16_well_formed(
               input, length, encoding == TILEFINCH_ENCODING_UTF16BE)) {
        JS_FreeValue(context, buffer);
        return JS_NULL;
    }
    /* Each byte becomes at most three UTF-8 bytes; keep the decoder's
       eight bytes of headroom so one call consumes everything. */
    size_t capacity = tilefinch_decoder_maximum_output(encoding, length) + 8u;
    unsigned char *output = js_malloc(context, capacity);
    if (output == NULL) {
        JS_FreeValue(context, buffer);
        return JS_EXCEPTION;
    }
    TilefinchDecoder decoder;
    tilefinch_decoder_init(&decoder, encoding);
    size_t remaining = length;
    size_t written = tilefinch_decoder_decode(
        &decoder, &input, &remaining, output, capacity, true);
    JS_FreeValue(context, buffer);
    bool refused = false;
    for (size_t at = 0; fatal && !utf16 && !refused && at + 3u <= written;
         at++)
        refused = output[at] == 0xefu && output[at + 1u] == 0xbfu
            && output[at + 2u] == 0xbdu;
    JSValue result = remaining != 0u
        ? JS_ThrowInternalError(context, "decoder output overflow")
        : refused ? JS_NULL
        : JS_NewStringLen(context, (const char *) output, written);
    js_free(context, output);
    return result;
}

JSValue js_rt_utf8_encode(JSContext *context,
                              JSValueConst this_value,
                              int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(context, "well-formed string required");
    const uint32_t maximum = 256u * 1024u;
    int over = js_rt_string_exceeds_bytes(context, argv[0], maximum);
    if (over < 0) return JS_EXCEPTION;
    if (over)
        return JS_ThrowRangeError(context,
                                  "encoded text exceeds bounded size");
    size_t length = 0u;
    const char *bytes = JS_ToCStringLen(context, &length, argv[0]);
    if (bytes == NULL) return JS_EXCEPTION;
    /* Keep TextEncoder bounded at its existing PSP-facing ceiling. The
       bootstrap first applies the Web IDL USVString conversion, so QuickJS's
       UTF-8 conversion never sees an unmatched surrogate here. */
    if (length > maximum) {
        JS_FreeCString(context, bytes);
        return JS_ThrowRangeError(context,
                                  "encoded text exceeds bounded size");
    }
    JSValue buffer = JS_NewArrayBufferCopy(
        context, (const uint8_t *) bytes, length);
    JS_FreeCString(context, bytes);
    if (JS_IsException(buffer)) return buffer;
    /* QuickJS's public constructor helper expects the optional byteOffset and
       length slots to be present even when they are undefined. Supplying only
       argv[0] lets its ArrayBuffer branch read beyond the argument array. */
    JSValueConst arguments[3] = { buffer, JS_UNDEFINED, JS_UNDEFINED };
    JSValue result = JS_NewTypedArray(
        context, 3, arguments, JS_TYPED_ARRAY_UINT8);
    JS_FreeValue(context, buffer);
    return result;
}

/* Prepare a Blob string, measure a well-formed chunk, or write a chunk
   into the admitted Blob. The two-argument form checks the only full
   string allocation (linearizing a rope) before QuickJS can attempt it.
   All other temporary allocations are limited to one 4097-unit chunk. */
JSValue js_rt_blob_utf8_chunk(JSContext *context, JSValueConst this_value,
                                 int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(context, "well-formed string required");
    JSValue units_value = JS_GetPropertyStr(context, argv[0], "length");
    uint32_t units = 0u;
    if (JS_IsException(units_value)
        || JS_ToUint32(context, &units, units_value) < 0) {
        JS_FreeValue(context, units_value);
        return JS_EXCEPTION;
    }
    JS_FreeValue(context, units_value);
    if (argc == 2) {
        if (JS_VALUE_GET_TAG(argv[0]) == JS_TAG_STRING)
            return JS_DupValue(context, argv[0]);
        double needed = 0.0;
        if (JS_ToFloat64(context, &needed, argv[1]) < 0) return JS_EXCEPTION;
        JSValue charge = JS_NewFloat64(context, needed + (double) units * 2.0);
        JSValue fits = js_rt_blob_fits(context, JS_UNDEFINED, 1, &charge);
        if (JS_IsException(fits)) return fits;
        if (!JS_ToBool(context, fits))
            return JS_ThrowRangeError(context, "Blob exceeds the page's memory");
        return JS_ToString(context, argv[0]);
    }
    if (units > 4097u)
        return JS_ThrowRangeError(context, "Blob text chunk exceeds bounded size");
    size_t length = 0u;
    const char *text = JS_ToCStringLen(context, &length, argv[0]);
    if (text == NULL) return JS_EXCEPTION;
    JSValue result = JS_NewInt32(context, (int32_t) length);
    if (argc >= 3 && length != 0u) {
        size_t capacity = 0u;
        uint32_t offset = 0u;
        if (JS_ToUint32(context, &offset, argv[2]) < 0) {
            result = JS_EXCEPTION;
        } else {
            uint8_t *out = JS_GetArrayBuffer(context, &capacity, argv[1]);
            if (out == NULL)
                result = JS_EXCEPTION;
            else if (offset > capacity || length > capacity - offset)
                result = JS_ThrowRangeError(context, "Blob text exceeds allocation");
            else
                memcpy(out + offset, text, length);
        }
    }
    JS_FreeCString(context, text);
    return result;
}

/* __tilefinchReadDataURL(url): [Content-Type, ArrayBuffer] for a fetch or
   XMLHttpRequest of a data: URL without its fragment; null when it is
   malformed or connect-src refuses it. */
JSValue js_rt_data_url_read(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || argc < 1) return JS_NULL;
    /* The policy matches a data: URL by its scheme alone. */
    if (bridge->document != NULL && !tilefinch_csp_allows_request_granted(
            &bridge->document->content_security_policy,
            TILEFINCH_DESTINATION_FETCH, "data:,", 0)) return JS_NULL;
    size_t url_length = 0;
    const char *url = JS_ToCStringLen(context, &url_length, argv[0]);
    if (url == NULL) return JS_EXCEPTION;
    unsigned char *data = NULL;
    size_t length = 0;
    char type[256];
    DataUrlDecodeResult decoded = data_url_decode(
        bridge->budget, url, url_length, url_length, &data, &length,
        type, sizeof(type));
    data_url_content_type(url, url_length, type, sizeof(type));
    JS_FreeCString(context, url);
    if (decoded == DATA_URL_NO_MEMORY) return JS_ThrowOutOfMemory(context);
    if (decoded != DATA_URL_DECODED) return JS_NULL;
    JSValue bytes = JS_NewArrayBufferCopy(context, data, length);
    budget_free(bridge->budget, data);
    if (JS_IsException(bytes)) return bytes;
    JSValue result = JS_NewArray(context);
    if (JS_IsException(result)) {
        JS_FreeValue(context, bytes);
        return result;
    }
    if (JS_DefinePropertyValueUint32(context, result, 0,
            JS_NewString(context, type), JS_PROP_C_W_E) < 0) {
        JS_FreeValue(context, bytes);
        JS_FreeValue(context, result);
        return JS_EXCEPTION;
    }
    if (JS_DefinePropertyValueUint32(context, result, 1, bytes,
                                     JS_PROP_C_W_E) < 0) {
        JS_FreeValue(context, result);
        return JS_EXCEPTION;
    }
    return result;
}

JSValue js_rt_media_matches(JSContext *context, JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 6 || !JS_IsString(argv[0])) return JS_FALSE;
    JSValue units_value = JS_GetPropertyStr(context, argv[0], "length");
    uint32_t units = 0;
    int32_t width, height, device_width, device_height;
    double resolution;
    bool valid = !JS_IsException(units_value)
        && JS_ToUint32(context, &units, units_value) >= 0;
    JS_FreeValue(context, units_value);
    if (!valid) return JS_EXCEPTION;
    if (units > 4096) return JS_FALSE;
    if (JS_ToInt32(context, &width, argv[1]) < 0
        || JS_ToInt32(context, &height, argv[2]) < 0
        || JS_ToFloat64(context, &resolution, argv[3]) < 0
        || JS_ToInt32(context, &device_width, argv[4]) < 0
        || JS_ToInt32(context, &device_height, argv[5]) < 0) return JS_EXCEPTION;
    size_t length = 0;
    const char *query = JS_ToCStringLen(context, &length, argv[0]);
    if (!query) return JS_EXCEPTION;
    bool matches = stylesheet_media_matches_viewport(
        width, height, resolution, device_width, device_height, query,
        length);
    JS_FreeCString(context, query);
    return JS_NewBool(context, matches);
}

JSValue js_rt_crypto_random_fill(JSContext *context,
                                     JSValueConst this_value,
                                     int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) {
        return JS_ThrowTypeError(context, "getRandomValues requires a typed array");
    }
    size_t offset = 0, length = 0, bytes_per_element = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(context, argv[0], &offset,
                                            &length, &bytes_per_element);
    if (JS_IsException(buffer)) return buffer;
    size_t buffer_length = 0;
    uint8_t *bytes = JS_GetArrayBuffer(context, &buffer_length, buffer);
    if (bytes == NULL || offset > buffer_length
        || length > buffer_length - offset || length > 65536) {
        JS_FreeValue(context, buffer);
        return JS_ThrowRangeError(context, "random request exceeds quota");
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    bool filled = true;
    if (bridge != NULL && bridge->deterministic_entropy) {
        size_t written = 0;
        while (written < length) {
            uint64_t random = js_rt_replay_random_next(&bridge->entropy_state);
            size_t chunk = length - written < sizeof(random)
                ? length - written : sizeof(random);
            /* One stream word is consumed per call chunk. Bytes are always
               emitted least-significant first, including on big-endian PSP
               toolchains, and an unused partial-word suffix is discarded. */
            for (size_t index = 0; index < chunk; index++) {
                bytes[offset + written + index] =
                    (uint8_t) (random >> (index * 8u));
            }
            written += chunk;
        }
    } else {
        filled = fill_secure_random(bytes + offset, length);
    }
    JS_FreeValue(context, buffer);
    if (!filled) {
        return JS_ThrowInternalError(context,
                                     "secure random source unavailable");
    }
    if (bridge != NULL && bridge->result != NULL) {
        js_rt_saturating_add_size(&bridge->result->crypto_random_calls, 1u);
        js_rt_saturating_add_size(&bridge->result->crypto_random_bytes,
                                  length);
    }
    return JS_DupValue(context, argv[0]);
}

/* Private structured-clone primitive. JavaScript validates the transferable
   with the captured ArrayBuffer byteLength getter before calling this sink;
   repeat the native class check so a poisoned bootstrap cannot detach an
   unrelated object. A WebAssembly.Memory buffer is never detached (its
   detach key forbids it). With a true second argument nothing is detached:
   the result says whether the buffer may be, so a transfer list can be
   refused before any of it commits. */
JSValue js_rt_detach_array_buffer(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) {
        return JS_ThrowTypeError(context, "ArrayBuffer transfer required");
    }
    size_t length = 0u;
    uint8_t *bytes = JS_GetArrayBuffer(context, &length, argv[0]);
    if (bytes == NULL && length != 0u) return JS_EXCEPTION;
    if (bytes == NULL) {
        /* A valid zero-length ArrayBuffer returns NULL without an exception.
           Calling byteLength through the platform's captured intrinsic has
           already established the brand; clear only a native class error. */
        JSValue exception = JS_GetException(context);
        if (!JS_IsUndefined(exception) && !JS_IsNull(exception)) {
            JS_FreeValue(context, exception);
            return JS_ThrowTypeError(context, "ArrayBuffer transfer required");
        }
        JS_FreeValue(context, exception);
    }
    bool detachable = !js_wasm_buffer_aliases_memory(context, argv[0]);
    if (argc > 1 && JS_ToBool(context, argv[1]))
        return JS_NewBool(context, detachable);
    if (!detachable) {
        return JS_ThrowTypeError(
            context, "a WebAssembly.Memory buffer cannot be detached");
    }
    JS_DetachArrayBuffer(context, argv[0]);
    return JS_UNDEFINED;
}

/* Structured clone must reject Proxy objects without executing any of their
   traps. JavaScript reflection cannot perform that brand check safely. */
JSValue js_rt_is_proxy(JSContext *context, JSValueConst this_value,
                           int argc, JSValueConst *argv)
{
    (void) context;
    (void) this_value;
    return JS_NewBool(context, argc > 0 && JS_IsProxy(argv[0]));
}

static JSValue js_crypto_start(JSContext *context,
                               const TilefinchWebJobParams *params,
                               bool sliced);

/* digest(source, algorithm, sliced): algorithm is a TilefinchWebDigest the
   bootstrap derived from the normalized WebCrypto name. */
JSValue js_rt_crypto_digest(JSContext *context,
                                JSValueConst this_value,
                                int argc, JSValueConst *argv)
{
    (void) this_value;
    int32_t algorithm = -1;
    if (argc < 2 || JS_ToInt32(context, &algorithm, argv[1]) != 0
        || algorithm < (int32_t) TILEFINCH_WEB_DIGEST_SHA1
        || algorithm > (int32_t) TILEFINCH_WEB_DIGEST_SHA512) {
        return JS_ThrowTypeError(context,
                                 "digest requires a byte view and algorithm");
    }
    size_t length = 0;
    const uint8_t *bytes = NULL;
    DomBridge *bridge = JS_GetContextOpaque(context);
    ScriptRuntime *host = bridge == NULL ? NULL : bridge->host;
    JSContext *candidates[1u + SCRIPT_FRAME_REALM_LIMIT
                             + SCRIPT_WORKER_REALM_LIMIT];
    size_t candidate_count = 0u;
    candidates[candidate_count++] = context;
    if (host != NULL) {
        for (size_t i = 0; i < SCRIPT_FRAME_REALM_LIMIT; i++) {
            JSContext *candidate = host->frame_realms[i].context;
            if (candidate != NULL && candidate != context)
                candidates[candidate_count++] = candidate;
        }
        for (size_t i = 0; i < SCRIPT_WORKER_REALM_LIMIT; i++) {
            JSContext *candidate = host->worker_realms[i].context;
            if (candidate != NULL && candidate != context)
                candidates[candidate_count++] = candidate;
        }
    }
    for (size_t i = 0; i < candidate_count && bytes == NULL; i++) {
        JSContext *candidate = candidates[i];
        size_t raw_length = 0;
        bytes = JS_GetArrayBuffer(candidate, &raw_length, argv[0]);
        if (bytes != NULL) {
            length = raw_length;
            break;
        }
        JSValue exception = JS_GetException(candidate);
        JS_FreeValue(candidate, exception);
        size_t offset = 0, view_length = 0, bytes_per_element = 0;
        JSValue buffer = JS_GetTypedArrayBuffer(
            candidate, argv[0], &offset, &view_length, &bytes_per_element);
        (void) bytes_per_element;
        if (JS_IsException(buffer)) {
            exception = JS_GetException(candidate);
            JS_FreeValue(candidate, exception);
            continue;
        }
        size_t buffer_length = 0;
        const uint8_t *buffer_bytes = JS_GetArrayBuffer(
            candidate, &buffer_length, buffer);
        bool valid = (buffer_bytes != NULL || buffer_length == 0)
            && offset <= buffer_length
            && view_length <= buffer_length - offset;
        if (valid) {
            bytes = buffer_bytes;
            if (offset != 0u) bytes += offset;
            length = view_length;
        }
        JS_FreeValue(candidate, buffer);
        if (!valid) {
            exception = JS_GetException(candidate);
            JS_FreeValue(candidate, exception);
        }
    }
    if (bytes == NULL && length == 0u)
        return JS_ThrowTypeError(context, "BufferSource required");
    if (length > SCRIPT_CRYPTO_DIGEST_INPUT_LIMIT) {
        return JS_ThrowRangeError(context,
                                  "digest input exceeds bounded size");
    }
    /* compat.js asks for a job (the third argument) when subtle-crypto.js
       can run one; a digest over a slice's work then returns one. */
    TilefinchWebJobParams params = {
        .kind = TILEFINCH_WEB_JOB_DIGEST,
        .hash = (TilefinchWebDigest) algorithm,
        .a = length == 0 ? NULL : bytes, .a_length = length
    };
    JSValue result = js_crypto_start(context, &params,
                                     argc > 2 && JS_ToBool(context, argv[2]));
    if (JS_IsNull(result))
        return JS_ThrowInternalError(context, "digest failed");
    if (!JS_IsException(result) && bridge != NULL && bridge->result != NULL) {
        js_rt_saturating_add_size(&bridge->result->crypto_digest_calls, 1u);
        js_rt_saturating_add_size(&bridge->result->crypto_digest_bytes,
                                  length);
    }
    return result;
}

/* A CryptoKey's secret: an object with no prototype and no properties
   that only compat.js's private key state holds, so page script never
   reaches the bytes. The finalizer zeroes them when the key is
   collected. */
typedef struct {
    size_t length;
    uint8_t bytes[];
} JsCryptoKeyData;

static JSClassID js_crypto_key_class_id;

static void js_crypto_key_finalizer(JSRuntime *runtime, JSValue value)
{
    JsCryptoKeyData *key = JS_GetOpaque(value, js_crypto_key_class_id);
    if (key == NULL) return;
    tilefinch_web_crypto_zeroize(key->bytes, key->length);
    js_free_rt(runtime, key);
}

static JSClassDef js_crypto_key_class = {
    .class_name = "CryptoKeyData",
    .finalizer = js_crypto_key_finalizer,
};

static bool js_crypto_class(JSRuntime *runtime, JSClassID *id,
                            const JSClassDef *definition)
{
    if (*id == 0) JS_NewClassID(id);
    return JS_IsRegisteredClass(runtime, *id)
        || JS_NewClass(runtime, *id, definition) >= 0;
}

/* The bootstrap passes its own Uint8Array copies of every BufferSource. */
static bool js_crypto_bytes(JSContext *context, JSValueConst value,
                            const uint8_t **bytes, size_t *length)
{
    size_t offset = 0, view_length = 0, element = 0, buffer_length = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(context, value, &offset,
                                            &view_length, &element);
    if (JS_IsException(buffer)) return false;
    const uint8_t *data = JS_GetArrayBuffer(context, &buffer_length, buffer);
    JS_FreeValue(context, buffer);
    if ((data == NULL && buffer_length != 0) || offset > buffer_length
        || view_length > buffer_length - offset) {
        JS_ThrowTypeError(context, "byte view required");
        return false;
    }
    *bytes = data == NULL ? NULL : data + offset;
    *length = view_length;
    return true;
}

/* key(bytes) makes key data from a Uint8Array, or returns null when it
   holds more than TILEFINCH_WEB_CRYPTO_INPUT_LIMIT bytes; key(data) copies
   the bytes back out as an ArrayBuffer (exportKey); key(data, true)
   duplicates the opaque native allocation without exposing any bytes. */
JSValue js_rt_crypto_key(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_ThrowTypeError(context, "key data required");
    JsCryptoKeyData *key = JS_GetOpaque(argv[0], js_crypto_key_class_id);
    const uint8_t *bytes = NULL;
    size_t length = 0;
    if (key != NULL) {
        if (argc < 2 || !JS_IsBool(argv[1]) || !JS_ToBool(context, argv[1]))
            return JS_NewArrayBufferCopy(context, key->bytes, key->length);
        bytes = key->bytes;
        length = key->length;
    } else if (!js_crypto_bytes(context, argv[0], &bytes, &length))
        return JS_EXCEPTION;
    if (length > TILEFINCH_WEB_CRYPTO_INPUT_LIMIT) return JS_NULL;
    if (!js_crypto_class(JS_GetRuntime(context), &js_crypto_key_class_id,
                         &js_crypto_key_class)) return JS_EXCEPTION;
    JSValue object = JS_NewObjectProtoClass(context, JS_NULL,
                                            js_crypto_key_class_id);
    if (JS_IsException(object)) return object;
    key = js_malloc(context, sizeof(*key) + length + 1u);
    if (key == NULL) {
        JS_FreeValue(context, object);
        return JS_EXCEPTION;
    }
    key->length = length;
    if (length != 0) memcpy(key->bytes, bytes, length);
    JS_SetOpaque(object, key);
    return object;
}

typedef enum {
    JS_CRYPTO_HMAC = 0,
    JS_CRYPTO_GCM_ENCRYPT,
    JS_CRYPTO_GCM_DECRYPT,
    JS_CRYPTO_CBC_ENCRYPT,
    JS_CRYPTO_CBC_DECRYPT,
    JS_CRYPTO_CTR,
    JS_CRYPTO_PBKDF2,
    JS_CRYPTO_HKDF,
    JS_CRYPTO_DIGEST,
    JS_CRYPTO_STEP
} JsCryptoOperation;

/* A slice's start and length: with the task boundaries' 16 ms advance
   limit, about two slices run per turn before input and presentation get
   one. */
typedef struct {
    uint64_t started, length;
} JsCryptoSlice;

static bool js_crypto_slice_more(void *context)
{
    const JsCryptoSlice *slice = context;
    uint64_t now = js_rt_monotonic_time_ns();
    return now >= slice->started && now - slice->started < slice->length;
}

static JsCryptoSlice js_crypto_slice(JSContext *context)
{
    JsCryptoSlice slice = {js_rt_monotonic_time_ns(), SCRIPT_CRYPTO_SLICE_NS};
#ifdef JS_RT_TEST_INSTRUMENTS
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge != NULL && bridge->host != NULL
        && bridge->host->crypto_slice_ns != 0)
        slice.length = bridge->host->crypto_slice_ns;
#else
    (void) context;
#endif
    return slice;
}

/* An operation run in slices (src/web_crypto.c), as an object with no
   prototype or properties that only the bootstrap's job records hold. It
   owns copies of the bytes it reads, so the caller's may change or be
   zeroed, and its output from the first slice on; the finalizer zeroes
   and frees what it still holds. */
typedef struct {
    TilefinchWebJob *job;
    uint8_t *copies, *output;
    size_t copies_length, capacity;
} JsCryptoJob;

static JSClassID js_crypto_job_class_id;

static void js_crypto_job_release(JSRuntime *runtime, JsCryptoJob *job)
{
    if (job->job != NULL) {
        tilefinch_web_job_end(job->job);
        js_free_rt(runtime, job->job);
    }
    tilefinch_web_crypto_zeroize(job->copies, job->copies_length);
    js_free_rt(runtime, job->copies);
    tilefinch_web_crypto_zeroize(job->output, job->capacity);
    js_free_rt(runtime, job->output);
    *job = (JsCryptoJob) {0};
}

static void js_crypto_job_finalizer(JSRuntime *runtime, JSValue value)
{
    JsCryptoJob *job = JS_GetOpaque(value, js_crypto_job_class_id);
    if (job == NULL) return;
    js_crypto_job_release(runtime, job);
    js_free_rt(runtime, job);
}

static JSClassDef js_crypto_job_class = {
    .class_name = "CryptoJob",
    .finalizer = js_crypto_job_finalizer,
};

static void js_crypto_free_output(JSRuntime *runtime, void *opaque,
                                  void *bytes)
{
    (void) opaque;
    js_free_rt(runtime, bytes);
}

/* A job object for params. With copy, the job reads copies of the bytes,
   so it may outlive the call; without, it must end within it. null for an
   OperationError. */
static JSValue js_crypto_new_job(JSContext *context,
                                 TilefinchWebJobParams params,
                                 size_t capacity, bool copy)
{
    JSValue object = JS_NewObjectProtoClass(context, JS_NULL,
                                            js_crypto_job_class_id);
    if (JS_IsException(object)) return object;
    JsCryptoJob *job = js_mallocz(context, sizeof(*job));
    if (job == NULL) {
        JS_FreeValue(context, object);
        return JS_EXCEPTION;
    }
    JS_SetOpaque(object, job);
    job->capacity = capacity != 0 ? capacity : 1u;
    const uint8_t **sources[] = {&params.key, &params.a, &params.b,
                                 &params.c};
    const size_t lengths[] = {params.key_length, params.a_length,
                              params.b_length, params.c_length};
    if (copy) {
        /* Each is at most a few MiB, so the sum cannot wrap. */
        for (size_t i = 0; i < 4u; i++) job->copies_length += lengths[i];
        job->copies = js_malloc(context, job->copies_length + 1u);
        if (job->copies == NULL) goto fail;
        uint8_t *at = job->copies;
        for (size_t i = 0; i < 4u; i++) {
            if (lengths[i] == 0) continue;
            memcpy(at, *sources[i], lengths[i]);
            *sources[i] = at;
            at += lengths[i];
        }
    }
    /* Zeroed, a job holds nothing to free. */
    job->job = js_mallocz(context, tilefinch_web_job_size());
    if (job->job == NULL) goto fail;
    if (tilefinch_web_job_begin(job->job, &params)) return object;
    JS_FreeValue(context, object);
    return JS_NULL;
fail:
    JS_FreeValue(context, object);
    return JS_EXCEPTION;
}

/* Runs a slice of job (all of it when whole): false while work remains,
   the output as an ArrayBuffer, or null for an OperationError. A job
   that settled holds nothing more. */
static JSValue js_crypto_step(JSContext *context, JsCryptoJob *job,
                              bool whole)
{
    if (job->job == NULL) return JS_NULL;
    if (job->output == NULL) {
        job->output = js_malloc(context, job->capacity);
        if (job->output == NULL) return JS_EXCEPTION;
    }
    JsCryptoSlice slice = js_crypto_slice(context);
    int status = tilefinch_web_job_run(job->job, job->output,
                                       whole ? NULL : js_crypto_slice_more,
                                       &slice);
    if (status == 0) return JS_FALSE;
    JSValue result = JS_NULL;
    if (status > 0) {
        /* The buffer takes the output without a copy. */
        result = JS_NewArrayBuffer(context, job->output,
                                   tilefinch_web_job_length(job->job),
                                   js_crypto_free_output, NULL, false);
        if (!JS_IsException(result)) job->output = NULL;
    }
    js_crypto_job_release(JS_GetRuntime(context), job);
    return result;
}

/* The output of params: in the call when its work fits a slice (or
   sliced is false), otherwise a job object to step. */
static JSValue js_crypto_start(JSContext *context,
                               const TilefinchWebJobParams *params,
                               bool sliced)
{
    size_t capacity = 0, work = 0;
    if (!tilefinch_web_job_plan(params, &capacity, &work)) return JS_NULL;
    if (!js_crypto_class(JS_GetRuntime(context), &js_crypto_job_class_id,
                         &js_crypto_job_class)) return JS_EXCEPTION;
    sliced = sliced && work > TILEFINCH_WEB_CRYPTO_SLICE_WORK;
    JSValue object = js_crypto_new_job(context, *params, capacity, sliced);
    if (sliced || JS_IsException(object) || JS_IsNull(object))
        return object;
    JSValue result = js_crypto_step(
        context, JS_GetOpaque(object, js_crypto_job_class_id), true);
    JS_FreeValue(context, object);
    return result;
}

/* run(operation, key data, a, b, c, d) -> ArrayBuffer, a job, or null for
   an OperationError. The bootstrap checks the WebCrypto parameter rules;
   the arguments by operation are
     HMAC: hash, data
     GCM: iv, additional data, data, tag bytes
     CBC: iv (16 bytes), data
     CTR: counter block, counter bits, data
     PBKDF2: hash, salt, iterations, job
     HKDF: hash, salt, info, output bytes.
   An operation whose work is over a slice
   (TILEFINCH_WEB_CRYPTO_SLICE_WORK) returns a job instead of its output,
   and run(step, job) runs its next slice: false while work remains, then
   its output or null. PBKDF2 runs one slice of its derivation and answers
   whether it is complete: the job (a Uint8Array the bootstrap holds) is
   the derivation's state (TilefinchWebPbkdf2State), then its output. */
JSValue js_rt_crypto_run(JSContext *context, JSValueConst this_value,
                             int argc, JSValueConst *argv)
{
    (void) this_value;
    int32_t operation = -1;
    uint32_t numbers[3] = {0, 0, 0};
    /* The native row declares six arguments, so QuickJS pads argv. */
    if (argc < 2 || JS_ToInt32(context, &operation, argv[0]) < 0
        || operation < JS_CRYPTO_HMAC || operation > JS_CRYPTO_STEP
        || operation == JS_CRYPTO_DIGEST)
        return JS_ThrowTypeError(context, "invalid crypto operation");
    if (operation == JS_CRYPTO_STEP) {
        JsCryptoJob *job = JS_GetOpaque(argv[1], js_crypto_job_class_id);
        if (job == NULL)
            return JS_ThrowTypeError(context, "invalid crypto operation");
        return js_crypto_step(context, job, false);
    }
    JsCryptoKeyData *key = JS_GetOpaque(argv[1], js_crypto_key_class_id);
    if (key == NULL)
        return JS_ThrowTypeError(context, "invalid crypto operation");
    const uint8_t *bytes[3] = {NULL, NULL, NULL};
    size_t lengths[3] = {0, 0, 0};
    /* Which of a..d are byte views (bit set); the others are numbers,
       taken in order. */
    static const uint8_t views[] = {
        0x2, 0x7, 0x7, 0x3, 0x3, 0x5, 0xa, 0x6
    };
    size_t view = 0, number = 0;
    for (int slot = 0; slot < 4; slot++) {
        JSValueConst value = argv[2 + slot];
        if (views[operation] & (1u << slot)) {
            if (view < 3 && !js_crypto_bytes(context, value, &bytes[view],
                                             &lengths[view]))
                return JS_EXCEPTION;
            size_t overhead = 0u;
            if (operation == JS_CRYPTO_PBKDF2 && view == 1)
                overhead = TILEFINCH_WEB_PBKDF2_STATE_BYTES;
            if ((operation == JS_CRYPTO_GCM_DECRYPT && view == 2)
                || (operation == JS_CRYPTO_CBC_DECRYPT && view == 1))
                overhead = 16u;
            if (view < 3 && lengths[view] >
                    TILEFINCH_WEB_CRYPTO_INPUT_LIMIT + overhead)
                return JS_NULL;
            view++;
        } else if (number < 3 && !JS_IsUndefined(value)) {
            if (JS_ToUint32(context, &numbers[number], value) < 0)
                return JS_EXCEPTION;
            number++;
        } else number++;
    }
    TilefinchWebDigest hash = (TilefinchWebDigest) numbers[0];
    if (operation == JS_CRYPTO_PBKDF2) {
        if (lengths[1] <= TILEFINCH_WEB_PBKDF2_STATE_BYTES) return JS_NULL;
        /* The bootstrap's own buffer, so it may be written. */
        uint8_t *job = (uint8_t *) bytes[1];
        TilefinchWebPbkdf2State state;
        memcpy(&state, job, sizeof(state));
        JsCryptoSlice slice = js_crypto_slice(context);
        int status = tilefinch_web_pbkdf2_slice(
            hash, key->bytes, key->length, bytes[0], lengths[0], numbers[1],
            job + sizeof(state), lengths[1] - sizeof(state), &state,
            js_crypto_slice_more, &slice);
        memcpy(job, &state, sizeof(state));
        tilefinch_web_crypto_zeroize(&state, sizeof(state));
        return status < 0 ? JS_NULL : JS_NewBool(context, status > 0);
    }
    /* The byte views are a, b and c in order; HKDF's output length is its
       second number, the tag or counter bits the others' first. */
    TilefinchWebJobParams params = {
        .kind = (TilefinchWebJobKind) operation, .hash = hash,
        .number = operation == JS_CRYPTO_HKDF ? numbers[1] : numbers[0],
        .key = key->bytes, .key_length = key->length,
        .a = bytes[0], .a_length = lengths[0],
        .b = bytes[1], .b_length = lengths[1],
        .c = bytes[2], .c_length = lengths[2]
    };
    return js_crypto_start(context, &params, true);
}

#define SCRIPT_COMPRESSION_INPUT_LIMIT (1024u * 1024u)
#define SCRIPT_COMPRESSION_OUTPUT_LIMIT \
    (SCRIPT_COMPRESSION_INPUT_LIMIT + 64u * 1024u)

static voidpf js_compression_allocate(voidpf opaque, uInt items, uInt size)
{
    Budget *budget = opaque;
    if (budget == NULL || (size != 0u && items > SIZE_MAX / size)) return NULL;
    return budget_calloc_category(
        budget, BUDGET_CATEGORY_JAVASCRIPT, items, size);
}

static void js_compression_free(voidpf opaque, voidpf address)
{
    if (opaque != NULL) budget_free(opaque, address);
}

static bool js_compression_buffer_source(
    JSContext *context, JSValueConst value, const uint8_t **bytes,
    size_t *length, JSValue *owner)
{
    *owner = JS_UNDEFINED;
    *length = 0;
    *bytes = JS_GetArrayBuffer(context, length, value);
    if (*bytes != NULL) return true;
    JSValue exception = JS_GetException(context);
    JS_FreeValue(context, exception);
    size_t offset = 0, view_length = 0, element_bytes = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(
        context, value, &offset, &view_length, &element_bytes);
    (void) element_bytes;
    if (JS_IsException(buffer)) return false;
    size_t buffer_length = 0;
    uint8_t *buffer_bytes = JS_GetArrayBuffer(
        context, &buffer_length, buffer);
    if ((buffer_bytes == NULL && buffer_length != 0)
        || offset > buffer_length || view_length > buffer_length - offset) {
        JS_FreeValue(context, buffer);
        return false;
    }
    *bytes = buffer_bytes == NULL ? NULL : buffer_bytes + offset;
    *length = view_length;
    *owner = buffer;
    return true;
}

enum {
    JS_OPFS_STAT = 0,
    JS_OPFS_CREATE,
    JS_OPFS_READ,
    JS_OPFS_WRITE,
    JS_OPFS_REMOVE,
    JS_OPFS_LIST,
    JS_OPFS_LOCK,
    JS_OPFS_UNLOCK
};

static JSValue js_opfs_result(JSContext *context, BrowserOpfsResult status)
{
    JSValue result = JS_NewArray(context);
    if (!JS_IsException(result)
        && JS_DefinePropertyValueUint32(
               context, result, 0, JS_NewInt32(context, status),
               JS_PROP_C_W_E) < 0) {
        JS_FreeValue(context, result);
        return JS_EXCEPTION;
    }
    return result;
}

/* One private command sink keeps the OPFS surface lazy while the native
   boundary remains authoritative for origin, secure-context, site-data and
   captive-portal policy. JavaScript supplies only a canonical path and
   bounded payload, never an origin. */
JSValue js_rt_opfs_command(JSContext *context, JSValueConst this_value,
                               int argc, JSValueConst *argv)
{
    (void) this_value;
    DomBridge *bridge = JS_GetContextOpaque(context);
    int32_t command = -1;
    if (argc < 2)
        return JS_ThrowTypeError(context, "OPFS command and path required");
    if (JS_ToInt32(context, &command, argv[0]) < 0) return JS_EXCEPTION;
    if (command == JS_OPFS_UNLOCK) {
        int64_t lease = 0;
        if (argc > 2 && JS_ToInt64(context, &lease, argv[2]) < 0)
            return JS_EXCEPTION;
        if (lease > 0 && bridge != NULL)
            browser_session_opfs_unlock(bridge->session, bridge, (uint64_t) lease);
        return JS_UNDEFINED;
    }
    const char *path = JS_ToCString(context, argv[1]);
    if (path == NULL) return JS_EXCEPTION;
    bool authorized = bridge != NULL && bridge->session != NULL
        && !bridge->opaque_origin && bridge->document_url != NULL
        && tilefinch_url_potentially_trustworthy(bridge->document_url)
        && browser_session_site_data_allowed(bridge->session)
        && !browser_session_captive_portal_active(bridge->session);
    if (!authorized) {
        JS_FreeCString(context, path);
        return js_opfs_result(context, BROWSER_OPFS_UNAVAILABLE);
    }
    BrowserOpfsResult status = BROWSER_OPFS_INVALID_PATH;
    BrowserOpfsView view = {0};
    JSValue result = JS_UNDEFINED;
    if (command == JS_OPFS_STAT) {
        status = browser_session_opfs_stat(
            bridge->session, bridge->document_url, path, &view);
        result = js_opfs_result(context, status);
        if (status == BROWSER_OPFS_OK && !JS_IsException(result)) {
            if (JS_DefinePropertyValueUint32(
                    context, result, 1,
                    JS_NewInt32(context, (int32_t) view.kind),
                    JS_PROP_C_W_E) < 0
                || JS_DefinePropertyValueUint32(
                       context, result, 2,
                       JS_NewInt64(context, (int64_t) view.data_length),
                       JS_PROP_C_W_E) < 0
                || JS_DefinePropertyValueUint32(
                       context, result, 3,
                       JS_NewInt64(context, view.last_modified_ms),
                       JS_PROP_C_W_E) < 0
                || JS_DefinePropertyValueUint32(
                       context, result, 4,
                       JS_NewInt64(context, (int64_t) view.generation),
                       JS_PROP_C_W_E) < 0) {
                JS_FreeValue(context, result);
                result = JS_EXCEPTION;
            }
        }
    } else if (command == JS_OPFS_CREATE) {
        int32_t kind = -1;
        if (argc > 2) {
            if (JS_ToInt32(context, &kind, argv[2]) < 0) {
                JS_FreeCString(context, path);
                return JS_EXCEPTION;
            }
            status = browser_session_opfs_create(
                bridge->session, bridge->document_url, path,
                (BrowserOpfsKind) kind);
        }
        result = js_opfs_result(context, status);
    } else if (command == JS_OPFS_READ) {
        status = browser_session_opfs_read(
            bridge->session, bridge->document_url, path, &view);
        if (status == BROWSER_OPFS_OK && view.kind != BROWSER_OPFS_FILE)
            status = BROWSER_OPFS_TYPE_MISMATCH;
        result = js_opfs_result(context, status);
        if (status == BROWSER_OPFS_OK && !JS_IsException(result)) {
            JSValue data = JS_NewArrayBufferCopy(
                context, view.data == NULL
                    ? (const uint8_t *) "" : view.data,
                view.data_length);
            if (JS_IsException(data)
                || JS_DefinePropertyValueUint32(
                       context, result, 1, data, JS_PROP_C_W_E) < 0
                || JS_DefinePropertyValueUint32(
                       context, result, 2,
                       JS_NewInt64(context, view.last_modified_ms),
                       JS_PROP_C_W_E) < 0
                || JS_DefinePropertyValueUint32(
                       context, result, 3,
                       JS_NewInt64(context, (int64_t) view.generation),
                       JS_PROP_C_W_E) < 0) {
                if (JS_IsException(data)) JS_FreeValue(context, data);
                JS_FreeValue(context, result);
                result = JS_EXCEPTION;
            }
        }
    } else if (command == JS_OPFS_WRITE) {
        const uint8_t *bytes = NULL;
        size_t length = 0;
        JSValue owner = JS_UNDEFINED;
        int64_t expected_generation = 0, shared_lease = 0;
        if (argc < 4) {
            JS_FreeCString(context, path);
            return JS_ThrowTypeError(context, "OPFS write requires bytes");
        }
        /* Coerce before borrowing the bytes: a valueOf() could otherwise
           detach the buffer under the pointer that is written to storage. */
        if (JS_ToInt64(context, &expected_generation, argv[3]) < 0
            || (argc > 4 && JS_ToInt64(context, &shared_lease, argv[4]) < 0)) {
            JS_FreeCString(context, path);
            return JS_EXCEPTION;
        }
        if (!js_compression_buffer_source(
                context, argv[2], &bytes, &length, &owner)) {
            JS_FreeCString(context, path);
            return JS_ThrowTypeError(context, "OPFS write requires bytes");
        }
        if (shared_lease > 0) {
            status = browser_session_opfs_commit_shared(bridge->session,
                bridge->document_url, path, bridge, (uint64_t) shared_lease,
                bytes, length);
        } else {
            status = browser_session_opfs_stat(
                bridge->session, bridge->document_url, path, &view);
            if (status == BROWSER_OPFS_OK) {
                if (expected_generation <= 0 || view.generation != (uint64_t) expected_generation)
                    status = BROWSER_OPFS_STALE;
                else {
                    status = browser_session_opfs_write(
                        bridge->session, bridge->document_url, path, bytes, length);
                    if (status == BROWSER_OPFS_OK)
                        status = browser_session_opfs_stat(
                            bridge->session, bridge->document_url, path, &view);
                }
            }
        }
        JS_FreeValue(context, owner);
        result = js_opfs_result(context, status);
        if (shared_lease == 0 && status == BROWSER_OPFS_OK && !JS_IsException(result)
            && JS_DefinePropertyValueUint32(
                   context, result, 1,
                   JS_NewInt64(context, (int64_t) view.generation),
                   JS_PROP_C_W_E) < 0) {
            JS_FreeValue(context, result);
            result = JS_EXCEPTION;
        }
    } else if (command == JS_OPFS_LOCK) {
        uint64_t lease = 0;
        status = browser_session_opfs_lock(
            bridge->session, bridge->document_url, path, bridge,
            argc > 2 && JS_ToBool(context, argv[2]) > 0, &lease);
        result = js_opfs_result(context, status);
        if (status == BROWSER_OPFS_OK
            && (JS_IsException(result) || JS_DefinePropertyValueUint32(
                    context, result, 1, JS_NewInt64(context, (int64_t) lease),
                    JS_PROP_C_W_E) < 0)) {
            browser_session_opfs_unlock(bridge->session, bridge, lease);
            JS_FreeValue(context, result);
            result = JS_EXCEPTION;
        }
    } else if (command == JS_OPFS_REMOVE) {
        int recursive = argc > 2 ? JS_ToBool(context, argv[2]) : 0;
        if (recursive < 0) {
            JS_FreeCString(context, path);
            return JS_EXCEPTION;
        }
        status = browser_session_opfs_remove(
            bridge->session, bridge->document_url, path,
            recursive > 0);
        result = js_opfs_result(context, status);
    } else if (command == JS_OPFS_LIST) {
        BrowserOpfsView parent_view = {0};
        status = browser_session_opfs_stat(
            bridge->session, bridge->document_url, path, &parent_view);
        if (status == BROWSER_OPFS_OK
            && parent_view.kind != BROWSER_OPFS_DIRECTORY)
            status = BROWSER_OPFS_TYPE_MISMATCH;
        result = js_opfs_result(context, status);
        if (status == BROWSER_OPFS_OK && !JS_IsException(result)) {
            uint32_t output = 1;
            for (size_t index = 0;
                 index < BROWSER_SITE_STORAGE_SITE_ITEMS; index++) {
                const char *name = NULL;
                BrowserOpfsResult child = browser_session_opfs_child(
                    bridge->session, bridge->document_url, path,
                    index, &name, &view);
                if (child == BROWSER_OPFS_NOT_FOUND) break;
                if (child != BROWSER_OPFS_OK || name == NULL) {
                    status = child;
                    break;
                }
                if (JS_DefinePropertyValueUint32(
                        context, result, output++,
                        JS_NewString(context, name), JS_PROP_C_W_E) < 0
                    || JS_DefinePropertyValueUint32(
                           context, result, output++,
                           JS_NewInt32(context, (int32_t) view.kind),
                           JS_PROP_C_W_E) < 0) {
                    if (JS_HasException(context)) {
                        JS_FreeValue(context, result);
                        JS_FreeCString(context, path);
                        return JS_EXCEPTION;
                    }
                    status = BROWSER_OPFS_QUOTA_EXCEEDED;
                    break;
                }
            }
            if (status != BROWSER_OPFS_OK) {
                JS_FreeValue(context, result);
                result = js_opfs_result(context, status);
            }
        }
    } else {
        result = js_opfs_result(context, BROWSER_OPFS_INVALID_PATH);
    }
    JS_FreeCString(context, path);
    return result;
}

/* Blob-URL Fetch bypasses the network scheduler, so it cannot use the
   completion-time SRI check in js_runtime_event_loop.c. Keep that local fast path
   fail-closed through the same bounded native verifier instead of silently
   accepting integrity metadata it advertised. */
JSValue js_rt_resource_integrity_verify(
    JSContext *context, JSValueConst this_value,
    int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 2) {
        return JS_ThrowTypeError(
            context, "integrity metadata and BufferSource required");
    }
    size_t metadata_length = 0;
    const char *metadata = JS_ToCStringLen(
        context, &metadata_length, argv[0]);
    if (metadata == NULL) return JS_EXCEPTION;
    const uint8_t *bytes = NULL;
    size_t length = 0;
    JSValue owner = JS_UNDEFINED;
    bool valid = metadata_length <= TILEFINCH_INTEGRITY_METADATA_LIMIT
        && strlen(metadata) == metadata_length
        && js_compression_buffer_source(
            context, argv[1], &bytes, &length, &owner);
    TilefinchIntegrityResult result = TILEFINCH_INTEGRITY_INVALID;
    if (valid) {
        result = tilefinch_resource_integrity_verify(
            metadata, metadata_length, bytes, length);
    }
    bool threw = JS_HasException(context);
    JS_FreeValue(context, owner);
    JS_FreeCString(context, metadata);
    if (threw) return JS_EXCEPTION;
    return JS_NewInt32(context, (int32_t) result);
}

static int js_compression_window_bits(const char *format, size_t length)
{
    if (length == 7 && memcmp(format, "deflate", 7) == 0)
        return MAX_WBITS;
    if (length == 11 && memcmp(format, "deflate-raw", 11) == 0)
        return -MAX_WBITS;
    if (length == 4 && memcmp(format, "gzip", 4) == 0)
        return MAX_WBITS + 16;
    return 0;
}

/* CompressionStream is installed lazily by streams.js.  This native seam is
   deliberately one-shot: the JavaScript facade owns a bounded list of input
   chunks and calls here only from flush().  That keeps zlib state out of the
   page lifecycle while replacing multi-million-opcode JavaScript codec
   fallbacks with a charged, bounded native operation. */
JSValue js_rt_compression_run(JSContext *context,
                                  JSValueConst this_value,
                                  int argc, JSValueConst *argv)
{
    (void) this_value;
    int32_t decompress = 0;
    if (argc < 3 || JS_ToInt32(context, &decompress, argv[0]) < 0)
        return JS_ThrowTypeError(context, "compression operation is required");
    size_t format_length = 0;
    const char *format = JS_ToCStringLen(
        context, &format_length, argv[1]);
    if (format == NULL) return JS_EXCEPTION;
    int window_bits = js_compression_window_bits(format, format_length);
    JS_FreeCString(context, format);
    if (window_bits == 0 || (decompress != 0 && decompress != 1))
        return JS_ThrowTypeError(context, "unsupported compression format");

    const uint8_t *input = NULL;
    size_t input_length = 0;
    JSValue input_owner = JS_UNDEFINED;
    if (!js_compression_buffer_source(
            context, argv[2], &input, &input_length, &input_owner)) {
        return JS_ThrowTypeError(context,
                                 "compression input must be a BufferSource");
    }
    if (input_length > SCRIPT_COMPRESSION_INPUT_LIMIT) {
        JS_FreeValue(context, input_owner);
        return JS_ThrowRangeError(context,
                                  "compression input exceeds bounded size");
    }
    DomBridge *bridge = JS_GetContextOpaque(context);
    if (bridge == NULL || bridge->budget == NULL) {
        JS_FreeValue(context, input_owner);
        return JS_ThrowInternalError(context,
                                     "compression runtime is detached");
    }

    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    stream.zalloc = js_compression_allocate;
    stream.zfree = js_compression_free;
    stream.opaque = bridge->budget;
    int status = decompress
        ? inflateInit2(&stream, window_bits)
        : deflateInit2(&stream, Z_BEST_SPEED, Z_DEFLATED, window_bits,
                       MAX_MEM_LEVEL, Z_DEFAULT_STRATEGY);
    if (status != Z_OK) {
        JS_FreeValue(context, input_owner);
        return status == Z_MEM_ERROR ? JS_ThrowOutOfMemory(context)
                                     : JS_ThrowInternalError(
                                           context,
                                           "could not initialize compression");
    }

    size_t capacity = 0;
    if (decompress) {
        capacity = input_length > 16u * 1024u
            ? input_length : 16u * 1024u;
        if (capacity > SCRIPT_COMPRESSION_OUTPUT_LIMIT)
            capacity = SCRIPT_COMPRESSION_OUTPUT_LIMIT;
    } else {
        uLong bound = deflateBound(&stream, (uLong) input_length);
        capacity = (size_t) bound;
        if (capacity < 64u) capacity = 64u;
    }
    uint8_t *output = capacity <= SCRIPT_COMPRESSION_OUTPUT_LIMIT
        ? budget_malloc_category(bridge->budget,
                                 BUDGET_CATEGORY_JAVASCRIPT, capacity)
        : NULL;
    if (output == NULL) {
        if (decompress) (void) inflateEnd(&stream);
        else (void) deflateEnd(&stream);
        JS_FreeValue(context, input_owner);
        return capacity > SCRIPT_COMPRESSION_OUTPUT_LIMIT
            ? JS_ThrowRangeError(context,
                                 "compressed output exceeds bounded size")
            : JS_ThrowOutOfMemory(context);
    }

    stream.next_in = (Bytef *) input;
    stream.avail_in = (uInt) input_length;
    stream.next_out = output;
    stream.avail_out = (uInt) capacity;
    size_t used = 0;
    bool complete = false;
    bool refused = false;
    for (size_t turn = 0; turn < 32u; turn++) {
        status = decompress ? inflate(&stream, Z_NO_FLUSH)
                            : deflate(&stream, Z_FINISH);
        used = capacity - stream.avail_out;
        if (status == Z_STREAM_END) {
            complete = stream.avail_in == 0;
            break;
        }
        if (status != Z_OK || !decompress || stream.avail_out != 0) break;
        if (capacity == SCRIPT_COMPRESSION_OUTPUT_LIMIT) {
            refused = true;
            break;
        }
        size_t grown = capacity > SCRIPT_COMPRESSION_OUTPUT_LIMIT / 2u
            ? SCRIPT_COMPRESSION_OUTPUT_LIMIT : capacity * 2u;
        uint8_t *replacement = budget_realloc_category(
            bridge->budget, BUDGET_CATEGORY_JAVASCRIPT, output, grown);
        if (replacement == NULL) {
            refused = true;
            break;
        }
        output = replacement;
        capacity = grown;
        stream.next_out = output + used;
        stream.avail_out = (uInt) (capacity - used);
    }
    if (decompress) (void) inflateEnd(&stream);
    else (void) deflateEnd(&stream);
    JS_FreeValue(context, input_owner);

    JSValue result = JS_EXCEPTION;
    if (complete) {
        result = JS_NewArrayBufferCopy(context, output, used);
    } else if (refused || status == Z_MEM_ERROR) {
        result = refused
            ? JS_ThrowRangeError(context,
                                 "decompressed output exceeds bounded size")
            : JS_ThrowOutOfMemory(context);
    } else {
        result = JS_ThrowTypeError(context, "invalid compressed data");
    }
    budget_free(bridge->budget, output);
    return result;
}

/* Base64 of `count` bytes from `source`, written to `output`. With
   `latin1_utf8`, `source` is validated UTF-8 of Latin-1 code units (one
   byte below 0x80, two bytes otherwise) and each unit is one input byte. */
static void base64_encode_into(char *output, const unsigned char *source,
                               size_t count, bool latin1_utf8)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t at = 0, destination = 0;
#define TILEFINCH_BASE64_NEXT_BYTE()                                       \
    (latin1_utf8 && source[at] >= 0x80u                                    \
         ? (at += 2u, (uint32_t) (((source[at - 2u] & 0x03u) << 6)         \
                                  | (source[at - 1u] & 0x3Fu)))            \
         : (uint32_t) source[at++])
    for (size_t remaining = count; remaining != 0;) {
        uint32_t a = TILEFINCH_BASE64_NEXT_BYTE();
        bool has_b = remaining > 1u, has_c = remaining > 2u;
        uint32_t b = has_b ? TILEFINCH_BASE64_NEXT_BYTE() : 0u;
        uint32_t c = has_c ? TILEFINCH_BASE64_NEXT_BYTE() : 0u;
        remaining -= has_c ? 3u : has_b ? 2u : 1u;
        uint32_t value = (a << 16) | (b << 8) | c;
        output[destination++] = alphabet[(value >> 18) & 63u];
        output[destination++] = alphabet[(value >> 12) & 63u];
        output[destination++] = has_b ? alphabet[(value >> 6) & 63u] : '=';
        output[destination++] = has_c ? alphabet[value & 63u] : '=';
    }
#undef TILEFINCH_BASE64_NEXT_BYTE
}

/* The base64 string of `count` input bytes. No fixed length cap: the
   result is one string charged to the realm's heap, so the realm's memory
   limit (and the engine's string length limit) bound it, and a refusal is
   an ordinary catchable exception. The output is written in place, with
   no intermediate copy. */
static JSValue base64_encoded_string(JSContext *context,
                                     const unsigned char *source,
                                     size_t count, bool latin1_utf8)
{
    if (count > (SIZE_MAX / 4u) * 3u - 2u)
        return JS_ThrowRangeError(context, "Invalid string length");
    size_t output_length = ((count + 2u) / 3u) * 4u;
    uint8_t *output = NULL;
    JSValue result = JS_NewStringLenLatin1UninitializedPortable(
        context, output_length, &output);
    if (JS_IsException(result)) return result;
    if (output_length != 0)
        base64_encode_into((char *) output, source, count, latin1_utf8);
    return result;
}

JSValue js_rt_base64_encode_bytes(JSContext *context,
                                      JSValueConst this_value,
                                      int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_ThrowTypeError(context, "byte array required");
    size_t offset = 0, length = 0, bytes_per_element = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(context, argv[0], &offset,
                                            &length, &bytes_per_element);
    if (JS_IsException(buffer)) return buffer;
    size_t buffer_length = 0;
    uint8_t *bytes = JS_GetArrayBuffer(context, &buffer_length, buffer);
    if (bytes == NULL || bytes_per_element != 1 || offset > buffer_length
        || length > buffer_length - offset) {
        JS_FreeValue(context, buffer);
        return JS_ThrowTypeError(context, "byte array required");
    }
    JSValue result = base64_encoded_string(context, bytes + offset, length,
                                           false);
    JS_FreeValue(context, buffer);
    return result;
}

/* btoa's work: the string's code units as bytes, refused at the first unit
   above 255 (returned as its index, so script can report it exactly as
   before), otherwise base64. The engine lends an ASCII string's own bytes,
   so the only allocation is the result; other strings cost their UTF-8
   copy, which is read in place. */
JSValue js_rt_base64_encode_latin1(JSContext *context,
                                       JSValueConst this_value,
                                       int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_ThrowTypeError(context, "string required");
    size_t utf8_length = 0;
    const char *utf8 = JS_ToCStringLen(context, &utf8_length, argv[0]);
    if (utf8 == NULL) return JS_EXCEPTION;
    const unsigned char *source = (const unsigned char *) utf8;
    size_t units = 0;
    int64_t bad = -1;
    for (size_t at = 0; at < utf8_length; units++) {
        unsigned char lead = source[at];
        if (lead < 0x80u) {
            at++;
        } else if ((lead == 0xC2u || lead == 0xC3u)
                   && utf8_length - at > 1u
                   && (source[at + 1u] & 0xC0u) == 0x80u) {
            at += 2u;
        } else {
            bad = (int64_t) units;
            break;
        }
    }
    JSValue result = bad >= 0 ? JS_NewInt64(context, bad)
        : base64_encoded_string(context, source, units,
                                units != utf8_length);
    JS_FreeCString(context, utf8);
    return result;
}

static int base64_digit(unsigned char value)
{
    if (value >= 'A' && value <= 'Z') return value - 'A';
    if (value >= 'a' && value <= 'z') return value - 'a' + 26;
    if (value >= '0' && value <= '9') return value - '0' + 52;
    if (value == '+') return 62;
    if (value == '/') return 63;
    return -1;
}

static bool base64_whitespace(unsigned char value)
{
    return value == '\t' || value == '\n' || value == '\f'
        || value == '\r' || value == ' ';
}

/* atob's work. Like the encoders it has no fixed length cap: valid input
   is ASCII, which the engine lends in place, so the only allocation is the
   result string (three quarters of the input), charged to and bounded by
   the realm's heap. */
JSValue js_rt_base64_decode_string(JSContext *context,
                                       JSValueConst this_value,
                                       int argc, JSValueConst *argv)
{
    (void) this_value;
    if (argc < 1) return JS_ThrowTypeError(context, "base64 string required");
    size_t length = 0;
    const char *input = JS_ToCStringLen(context, &length, argv[0]);
    if (input == NULL) return JS_EXCEPTION;
    size_t digit_count = 0, padding = 0;
    bool padding_started = false, valid = true;
    for (size_t i = 0; i < length; i++) {
        unsigned char value = (unsigned char) input[i];
        if (base64_whitespace(value)) continue;
        if (value == '=') {
            padding_started = true;
            if (++padding > 2u) valid = false;
        } else if (base64_digit(value) < 0 || padding_started) {
            valid = false;
        } else {
            digit_count++;
        }
    }
    size_t remainder = digit_count % 4u;
    if ((padding == 0 && remainder == 1u)
        || (padding != 0
            && ((digit_count + padding) % 4u != 0u
                || (padding == 1u && remainder != 3u)
                || (padding == 2u && remainder != 2u)))) {
        valid = false;
    }
    if (!valid) {
        JS_FreeCString(context, input);
        return JS_ThrowTypeError(context, "invalid base64 input");
    }
    size_t output_capacity = (digit_count / 4u) * 3u
                             + (remainder == 0u ? 0u : remainder - 1u);
    uint8_t *output = NULL;
    JSValue result = JS_NewStringLenLatin1UninitializedPortable(
        context, output_capacity, &output);
    if (JS_IsException(result)) {
        JS_FreeCString(context, input);
        return JS_EXCEPTION;
    }
    size_t destination = 0;
    uint32_t packed = 0;
    unsigned group = 0;
    for (size_t source = 0; source < length; source++) {
        unsigned char value = (unsigned char) input[source];
        if (base64_whitespace(value) || value == '=') continue;
        packed = (packed << 6) | (uint32_t) base64_digit(value);
        if (++group == 4u) {
            output[destination++] = (uint8_t) (packed >> 16);
            output[destination++] = (uint8_t) (packed >> 8);
            output[destination++] = (uint8_t) packed;
            packed = 0;
            group = 0;
        }
    }
    if (group == 2u) {
        output[destination++] = (uint8_t) (packed >> 4);
    } else if (group == 3u) {
        output[destination++] = (uint8_t) (packed >> 10);
        output[destination++] = (uint8_t) (packed >> 2);
    }
    if (destination != output_capacity) {
        JS_FreeValue(context, result);
        result = JS_ThrowTypeError(context, "invalid base64 input");
    }
    JS_FreeCString(context, input);
    return result;
}
