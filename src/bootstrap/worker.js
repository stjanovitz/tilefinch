/* Native evaluates this script directly to obtain its installer closure and
   passes privileged realm/worker capabilities as arguments without ever
   binding an installer property on globalThis. */
((
  runWorkerNative,
  traceWorkerNative,
  createWorkerRealmNative,
  destroyWorkerRealmNative,
  creatorOrigin,
  creatorSecureContext,
  creatorURL,
  trustedEvent,
  /* dom.js's private share, for the timer cancel, the crypto-scope stop
     and, once IndexedDB loads, a worker's own IndexedDB factory. */
  share,
  fontShorthandValid,
) => {
  const { stopCryptoScope, cancelTimer, eventState,
    setCryptoBufferNormalizer } = share;
  /* Dispatch passes Event's phase numbers (1 capturing, 2 at target,
     3 bubbling) as literals instead of reading them from the global Event,
     which a page can replace. */
  /* Worker is intentionally a first-use module. Ordinary pages should not pay
     to compile its message/lifecycle machinery merely because the constructor
     is standards-visible. */
  /* Loaded after the page may have replaced these globals: build
     errors, promises and platform objects with the constructors
     hardening.js captured. */
  const { defineProperty, getOwnPropertyDescriptor, ownKeys,
    Error, TypeError, RangeError, DOMException, Promise, promiseThen, Map, Set,
    WeakRef, Proxy, Array, URL, Headers, Response, Blob, TextEncoder,
    TextDecoder, URLSearchParams, AbortController, Request,
    /* The lifetime and fetch controllers below are the browser's own: they
       abort and give their signals with AbortController's own methods. */
    abortController: abortWith, controllerSignal, signalReason,
    setForEach: trustedSetForEach, setClear: trustedSetClear,
    setDelete: trustedSetDelete, setSize: trustedSetSize,
    weakRefDeref: trustedWeakRefDeref } =
    globalThis.__tilefinchEventInterfaces;
  /* WebIDL: postMessage's message argument is required. */
  const requireMessage = (count, owner) => {
    if (!count)
      throw new TypeError(
        `Failed to execute 'postMessage' on '${owner}': 1 argument required, but only 0 present.`);
  };
  const blobForURL = globalThis.__tilefinchBlobForURL,
    trustedString = globalThis.__tilefinchTrustedString,
    workerIntrinsics = globalThis.__tilefinchWorkerIntrinsics,
    cloneWorkerValue = globalThis.__tilefinchCloneWorkerValue,
    workerCloneIntrinsics = globalThis.__tilefinchWorkerCloneIntrinsics,
    createPrivateWeakMap = globalThis.__tilefinchCreatePrivateWeakMap,
    createMessageEvent = globalThis.__tilefinchCreateMessageEvent,
    /* hardening.js captured it before author code ran; this module loads on
       first use, after the page may have replaced Event. */
    createEvent = globalThis.__tilefinchCreateEvent,
    isEvent = globalThis.__tilefinchIsEvent,
    /* Worker, its global scopes and their performance objects extend it;
       the worker realm's initializer receives the same table. */
    eventInterfaces = globalThis.__tilefinchEventInterfaces,
    /* Handler attributes, the worker global's own listener methods and
       the browser's bookkeeping listeners register through the captured
       pair, never through a page's patched EventTarget.prototype. */
    { EventTarget, addListener, removeListener, dispatch } = eventInterfaces,
    fetchForWorker = globalThis.__tilefinchFetchForWorker,
    fetchWorkerScript = globalThis.__tilefinchFetchWorkerScript,
    fetchWorkerScriptSync = globalThis.__tilefinchFetchWorkerScriptSync,
    {
      PerformanceEntry: PerformanceEntryCtor,
      PerformanceResourceTiming: PerformanceResourceTimingCtor,
      PerformanceObserverEntryList: PerformanceObserverEntryListCtor,
    } = eventInterfaces,
    markNative = globalThis.__tilefinchMarkNativeFunction,
    invokeEventTargetCheckpointed =
      globalThis.__tilefinchInvokeEventTargetCheckpointed,
    createWorkerCrypto = globalThis.__tilefinchCreateWorkerCrypto,
    normalizeTimerDelay = globalThis.__tilefinchNormalizeTimerDelay,
    scheduleTask = globalThis.__tilefinchScheduleTask,
    scheduleOwnedTimer = globalThis.__tilefinchScheduleOwnedTimer,
    createWorkerPerformance = globalThis.__tilefinchCreateWorkerPerformance,
    createTrustedTypesRealm =
      globalThis.__tilefinchCreateTrustedTypesRealm,
    createWorkerXHR = globalThis.__tilefinchCreateWorkerXHR,
    abortXHRForWorker = globalThis.__tilefinchAbortXHRForWorker,
    /* FileReader and IndexedDB are lazy modules: each publishes its abort
       hook when it loads, and a worker that has used neither holds none. */
    abortFileReaderForWorker = (reader) => {
      const abort = globalThis.__tilefinchAbortFileReaderForWorker;
      return typeof abort === "function" ? abort(reader) : false;
    },
    abortIndexedDBForWorker = (database) => {
      const abort = globalThis.__tilefinchAbortIndexedDBForWorker;
      return typeof abort === "function" ? abort(database) : false;
    },
    blobTextForWorker = globalThis.__tilefinchBlobText,
    closeWebSocketForWorker = (socket) => {
      const close = globalThis.__tilefinchCloseWebSocketForWorker;
      return typeof close === "function" ? close(socket) : false;
    },
    ownerNavigator = globalThis.navigator,
    workerOrigin = trustedString(creatorOrigin),
    workerSecureContext = creatorSecureContext === true,
    workerCreatorURL = trustedString(creatorURL);
  if (
    typeof runWorkerNative !== "function" ||
    typeof traceWorkerNative !== "function" ||
    typeof createWorkerRealmNative !== "function" ||
    typeof destroyWorkerRealmNative !== "function" ||
    typeof blobForURL !== "function" ||
    typeof trustedString !== "function" ||
    !workerIntrinsics || typeof workerIntrinsics.sourceForBlob !== "function" ||
    typeof workerIntrinsics.createPrivateSlot !== "function" ||
    typeof workerIntrinsics.keys !== "function" ||
    typeof workerIntrinsics.apply !== "function" ||
    typeof workerIntrinsics.gpu !== "function" ||
    typeof workerIntrinsics.gpuFormat !== "function" ||
    typeof workerIntrinsics.typeError !== "function" ||
    typeof cloneWorkerValue !== "function" ||
    !workerCloneIntrinsics ||
    typeof workerCloneIntrinsics.capture !== "function" ||
    !workerCloneIntrinsics.owner ||
    typeof createPrivateWeakMap !== "function" ||
    typeof createMessageEvent !== "function" ||
    typeof fetchForWorker !== "function" ||
    typeof fetchWorkerScript !== "function" ||
    typeof fetchWorkerScriptSync !== "function" ||
    typeof PerformanceEntryCtor !== "function" ||
    typeof PerformanceResourceTimingCtor !== "function" ||
    typeof PerformanceObserverEntryListCtor !== "function" ||
    typeof invokeEventTargetCheckpointed !== "function" ||
    typeof createWorkerCrypto !== "function" ||
    typeof setCryptoBufferNormalizer !== "function" ||
    typeof stopCryptoScope !== "function" ||
    typeof normalizeTimerDelay !== "function" ||
    typeof scheduleTask !== "function" ||
    typeof scheduleOwnedTimer !== "function" ||
    typeof cancelTimer !== "function" ||
    typeof createWorkerPerformance !== "function" ||
    typeof createTrustedTypesRealm !== "function" ||
    typeof createWorkerXHR !== "function" ||
    typeof abortXHRForWorker !== "function" ||
    typeof abortFileReaderForWorker !== "function" ||
    typeof blobTextForWorker !== "function" ||
    typeof closeWebSocketForWorker !== "function" ||
    typeof trustedEvent !== "function"
  )
    throw new Error("Worker bootstrap is unavailable");

  const workerSourceForBlob = (blob) => workerIntrinsics.sourceForBlob(blob);
  /* Dedicated workers share selected Web Platform constructors with their
     owner, but never the owner's arbitrary global properties.  Keep this
     list explicit: the worker realm has its own ECMAScript intrinsics, while
     lazily installed platform groups (WebAssembly, streams, WebSocket, ...)
     remain discoverable after Worker construction. */
  const workerSharedGlobalNames = new Set([
    "AbortController", "AbortSignal", "AnimationEvent", "BroadcastChannel", "ByteLengthQueuingStrategy",
    "CompressionStream", "CountQueuingStrategy", "Crypto", "CryptoKey",
    "DecompressionStream", "DOMException", "DOMRect", "ErrorEvent", "Event", "EventSource",
    "EventTarget", "File", "FileList", "FileReader", "FormData", "ImageData",
    "FileSystemHandle", "FileSystemFileHandle", "FileSystemDirectoryHandle",
    "FileSystemWritableFileStream", "FileSystemSyncAccessHandle",
    "FileReaderSync",
    "MessageChannel", "MessageEvent", "MessagePort",
    "PerformanceEntry", "PerformanceMeasure", "PerformanceMark",
    "PerformanceObserverEntryList", "PerformanceResourceTiming", "ReadableStream",
    "ReadableByteStreamController", "ReadableStreamBYOBReader", "ReadableStreamBYOBRequest",
    "ReadableStreamDefaultController", "ReadableStreamDefaultReader",
    "CloseEvent", "CustomEvent", "ProgressEvent", "XMLHttpRequest",
    "XMLHttpRequestEventTarget", "XMLHttpRequestUpload",
    "IDBCursor", "IDBCursorWithValue", "IDBDatabase", "IDBFactory", "IDBIndex",
    "IDBKeyRange", "IDBObjectStore", "IDBOpenDBRequest", "IDBRequest",
    "IDBTransaction", "indexedDB", "Intl",
    "GPU", "NavigatorUAData", "NetworkInformation", "Permissions",
    "PermissionStatus", "StorageManager", "SubtleCrypto", "TextDecoderStream",
    "TextEncoderStream", "TransformStream", "WGSLLanguageFeatures",
    "TransformStreamDefaultController", "WebAssembly", "WebSocket", "WritableStream",
    "WritableStreamDefaultController", "WritableStreamDefaultWriter", "console",
  ]);
  /* The owner-backed fallback above keeps platform groups lazy, but returning
     an owner-realm constructor directly gives it the owner's Function
     prototype. Dedicated workers have their own realm, so install worker-local
     lazy accessors for the constructors sites commonly inspect. The accessor
     does not touch the owner group until author code requests the name. */
  /* Worker code shares the owner's Event and EventTarget globals, which
     the owner page may have replaced, so the initializer's classes extend
     the owner's captured interfaces (scope.__tilefinchWorkerEventInterfaces
     below). It runs before the worker's script, so the error and promise
     constructors it builds with are captured from the worker's own global
     then, not read after that script may have replaced them. */
  const workerRealmConstructorInit = `(()=>{
    const {Event,EventTarget}=globalThis.__tilefinchWorkerEventInterfaces;
    delete globalThis.__tilefinchWorkerEventInterfaces;
    const {TypeError,RangeError,DOMException,Promise}=globalThis;
    const fontSyntax=globalThis.__tilefinchWorkerFontShorthand;
    delete globalThis.__tilefinchWorkerFontShorthand;
    const root=globalThis,proto=Object.getPrototypeOf(root),
      hasInstance=Function.prototype[Symbol.hasInstance],
      names=['AnimationEvent','XMLHttpRequest','XMLHttpRequestEventTarget',
        'XMLHttpRequestUpload','FileReader','File','FileList','CustomEvent',
        'ProgressEvent','CloseEvent','DOMRect','IDBFactory','IDBDatabase',
        'IDBRequest','IDBOpenDBRequest','IDBKeyRange','IDBTransaction',
        'IDBObjectStore','IDBIndex','IDBCursor','IDBCursorWithValue',
        'Permissions','PermissionStatus','StorageManager','GPU',
        'FileSystemHandle','FileSystemFileHandle','FileSystemDirectoryHandle',
        'FileSystemWritableFileStream','FileSystemSyncAccessHandle',
        'WGSLLanguageFeatures'],
      localMethod=(original,name)=>{
        if(typeof original!=='function')return original;
        const local=function(...args){return Reflect.apply(original,this,args)};
        try{Object.defineProperty(local,'name',{value:name,configurable:true})}
        catch(_){}
        return local;
      },
      localCallable=(original,name)=>{
        if(typeof original!=='function')return original;
        let local;
        if(Object.prototype.hasOwnProperty.call(original,'prototype')){
          local=function(...args){
            if(new.target)return Reflect.construct(original,args,new.target);
            return Reflect.apply(original,this,args);
          };
          const originalPrototype=original.prototype,
            inherited=Object.create(Object.getPrototypeOf(originalPrototype));
          for(const key of Reflect.ownKeys(originalPrototype)){
            if(key==='constructor')continue;
            const descriptor=Object.getOwnPropertyDescriptor(
              originalPrototype,key);
            if(!descriptor)continue;
            if(typeof descriptor.value==='function')
              descriptor.value=localMethod(descriptor.value,String(key));
            if(typeof descriptor.get==='function')
              descriptor.get=localMethod(descriptor.get,'get '+String(key));
            if(typeof descriptor.set==='function')
              descriptor.set=localMethod(descriptor.set,'set '+String(key));
            try{Object.defineProperty(inherited,key,descriptor)}catch(_){}
          }
          local.prototype=name==='StorageManager'?new Proxy(inherited,{
            get(target,key,receiver){return key==='persist'?undefined:
              Reflect.get(target,key,receiver)},
            has(target,key){return key==='persist'?false:Reflect.has(target,key)}
          }):inherited;
          Object.defineProperty(local.prototype,'constructor',{
            value:local,writable:true,configurable:true});
          /* IndexedDB hands out the owner's objects: they are instances
             of the local interface too (a subclass keeps its own test). */
          if(name.startsWith('IDB'))Object.defineProperty(local,
            Symbol.hasInstance,{configurable:true,value:{[Symbol.hasInstance](
              value){return Reflect.apply(hasInstance,this,[value])||
                this===local&&Reflect.apply(hasInstance,original,[value])}
            }[Symbol.hasInstance]});
        }else local=localMethod(original,name);
        try{Object.defineProperty(local,'name',{value:name,configurable:true})}
        catch(_){}
        for(const key of Reflect.ownKeys(original)){
          if(key==='name'||key==='length'||key==='prototype')continue;
          try{Object.defineProperty(local,key,
            Object.getOwnPropertyDescriptor(original,key))}catch(_){}
        }
        return local;
      },
      install=(name,transform=localCallable)=>{
        Object.defineProperty(root,name,{configurable:true,enumerable:false,
          get(){
            const original=Reflect.get(proto,name,root),
              local=transform(original,name);
            Object.defineProperty(root,name,{value:local,writable:true,
              configurable:true,enumerable:false});
            return local;
          },
          set(value){Object.defineProperty(root,name,{value,writable:true,
            configurable:true,enumerable:false})}
        });
      },
      installConstants=(constructor,pairs)=>{
        for(const [name,value] of pairs)
          for(const holder of [constructor,constructor.prototype])
            Object.defineProperty(holder,name,{value,enumerable:true,
              writable:false,configurable:false});
      };
    for(const name of names)install(name);
    // Like document.fonts, expose the collection independently of whether
    // this realm can construct/load author fonts. No document is needed.
    let fontSet;
    const fontToken={}, fontReady=new WeakMap(),
      requireFonts=value=>{
        if(!fontReady.has(value))throw new TypeError('Illegal invocation');
        return fontReady.get(value);
      },
      parseFont=font=>{
        if(!fontSyntax(String(font)))
          throw new DOMException('Could not parse font','SyntaxError');
      };
    class FontFaceSet extends EventTarget{
      constructor(token){
        if(token!==fontToken)throw new TypeError('Illegal constructor');
        super();fontReady.set(this,Promise.resolve(this));
      }
      get ready(){return requireFonts(this)}
      get status(){requireFonts(this);return 'loaded'}
      get size(){requireFonts(this);return 0}
      add(){requireFonts(this);throw new TypeError('Argument 1 is not a FontFace')}
      delete(){requireFonts(this);return false}
      has(){requireFonts(this);return false}
      clear(){requireFonts(this)}
      check(font){requireFonts(this);parseFont(font);return true}
      load(font){
        try{requireFonts(this);parseFont(font);return Promise.resolve([])}
        catch(error){return Promise.reject(error)}
      }
      forEach(callback){
        requireFonts(this);
        if(typeof callback!=='function')throw new TypeError('Not a function');
      }
      values(){requireFonts(this);return [].values()}
    }
    Object.defineProperty(FontFaceSet.prototype,Symbol.toStringTag,
      {value:'FontFaceSet',configurable:true});
    FontFaceSet.prototype.keys=FontFaceSet.prototype.entries=
      FontFaceSet.prototype[Symbol.iterator]=FontFaceSet.prototype.values;
    Object.defineProperty(root,'FontFaceSet',
      {value:FontFaceSet,writable:true,configurable:true});
    Object.defineProperty(root,'fonts',
      {get:()=>fontSet||(fontSet=new FontFaceSet(fontToken)),configurable:true});
    install('ImageData',OwnerImageData=>class ImageData{
      constructor(...args){
        /* Share the bounded canvas validator/allocation, but expose a local
           view and prototype. Typed-array input retains its exact identity. */
        const owner=new OwnerImageData(...args),source=owner.data,
          data=args[0] instanceof Uint8ClampedArray?args[0]:
            new Uint8ClampedArray(source.buffer,source.byteOffset,source.length);
        Object.defineProperties(this,{
          data:{value:data,enumerable:true},
          width:{value:owner.width,enumerable:true},
          height:{value:owner.height,enumerable:true},
          colorSpace:{value:owner.colorSpace,enumerable:true}
        });
      }
    });
    install('Intl',original=>{
      if(!original||typeof original!=='object')return original;
      const local={};
      for(const key of Reflect.ownKeys(original)){
        const descriptor=Object.getOwnPropertyDescriptor(original,key);
        if(descriptor&&'value'in descriptor&&typeof descriptor.value==='function')
          descriptor.value=localCallable(descriptor.value,String(key));
        try{Object.defineProperty(local,key,descriptor)}catch(_){}
      }
      return local;
    });
    {
      /* Encoding objects are realm-local Web Platform objects. Merely copying
         the owner's constructors makes encode() return owner Uint8Arrays and
         makes encodeInto()/decode() reject valid worker-local BufferSources
         through the owner's instanceof checks. Keep the mature bounded
         codecs as the implementation core, but adapt every public value at
         this realm boundary. */
      const OwnerEncoder=root.TextEncoder,OwnerDecoder=root.TextDecoder,
        encoderStates=new WeakMap(),decoderStates=new WeakMap(),
        ownerEncode=OwnerEncoder.prototype.encode,
        ownerDecode=OwnerDecoder.prototype.decode,
        cloneBytes=structuredClone,
        localError=error=>{
          if(error&&error.name==='RangeError')return new RangeError(error.message);
          if(error&&error.name==='TypeError')return new TypeError(error.message);
          return error;
        },
        encoderState=value=>{
          const state=encoderStates.get(value);
          if(!state)throw new TypeError('Illegal invocation');
          return state;
        },
        decoderState=value=>{
          const state=decoderStates.get(value);
          if(!state)throw new TypeError('Illegal invocation');
          return state;
        };
      class TextEncoder{
        constructor(){encoderStates.set(this,new OwnerEncoder())}
        get encoding(){encoderState(this);return 'utf-8'}
        encode(input=''){
          const state=encoderState(this);
          try{
            const source=Reflect.apply(ownerEncode,state,[String(input)]);
            return cloneBytes(source);
          }catch(error){throw localError(error)}
        }
        encodeInto(source,destination){
          encoderState(this);
          if(!(destination instanceof Uint8Array))
            throw new TypeError('Uint8Array destination required');
          const text=String(source);
          let read=0,written=0;
          while(read<text.length){
            const first=text.charCodeAt(read),pair=first>=0xd800&&first<=0xdbff&&
              read+1<text.length&&text.charCodeAt(read+1)>=0xdc00&&
              text.charCodeAt(read+1)<=0xdfff,
              units=pair?2:1,
              cp=pair?0x10000+((first-0xd800)<<10)+
                (text.charCodeAt(read+1)-0xdc00):
                first>=0xd800&&first<=0xdfff?0xfffd:first,
              need=cp<=0x7f?1:cp<=0x7ff?2:cp<=0xffff?3:4;
            if(written+need>destination.byteLength)break;
            if(need===1)destination[written]=cp;
            else if(need===2){
              destination[written]=0xc0|(cp>>6);
              destination[written+1]=0x80|(cp&0x3f);
            }else if(need===3){
              destination[written]=0xe0|(cp>>12);
              destination[written+1]=0x80|((cp>>6)&0x3f);
              destination[written+2]=0x80|(cp&0x3f);
            }else{
              destination[written]=0xf0|(cp>>18);
              destination[written+1]=0x80|((cp>>12)&0x3f);
              destination[written+2]=0x80|((cp>>6)&0x3f);
              destination[written+3]=0x80|(cp&0x3f);
            }
            written+=need;read+=units;
          }
          return {read,written};
        }
      }
      class TextDecoder{
        constructor(label='utf-8',options={}){
          try{decoderStates.set(this,new OwnerDecoder(label,options))}
          catch(error){throw localError(error)}
        }
        get encoding(){return decoderState(this).encoding}
        get fatal(){return decoderState(this).fatal}
        get ignoreBOM(){return decoderState(this).ignoreBOM}
        decode(input,options={}){
          const state=decoderState(this);
          if(input instanceof ArrayBuffer)input=new Uint8Array(input);
          try{return Reflect.apply(ownerDecode,state,[input,options])}
          catch(error){throw localError(error)}
        }
      }
      Object.defineProperty(TextEncoder.prototype,Symbol.toStringTag,
        {configurable:true,value:'TextEncoder'});
      Object.defineProperty(TextDecoder.prototype,Symbol.toStringTag,
        {configurable:true,value:'TextDecoder'});
      root.TextEncoder=TextEncoder;root.TextDecoder=TextDecoder;
    }
    {
      /* The transport and body stores are shared with the owner, but Web IDL
         objects returned to author code belong to the current realm. Adapt
         promise settlement and container values here instead of duplicating
         the bounded fetch machine or exposing its private state. */
      const OwnerHeaders=root.Headers,OwnerRequest=root.Request,
        OwnerResponse=root.Response,ownerFetch=root.fetch,
        localPromise=value=>new Promise((resolve,reject)=>
          Promise.resolve(value).then(resolve,reject)),
        localBuffer=value=>{
          const source=new Uint8Array(value),copy=new Uint8Array(source.length);
          copy.set(source);return copy.buffer;
        },
        requestArrayBuffer=OwnerRequest.prototype.arrayBuffer,
        requestText=OwnerRequest.prototype.text,
        requestBlob=OwnerRequest.prototype.blob,
        requestFormData=OwnerRequest.prototype.formData,
        requestClone=OwnerRequest.prototype.clone,
        responseArrayBuffer=OwnerResponse.prototype.arrayBuffer,
        responseText=OwnerResponse.prototype.text,
        responseBlob=OwnerResponse.prototype.blob,
        responseFormData=OwnerResponse.prototype.formData,
        responseClone=OwnerResponse.prototype.clone;
      class Headers extends OwnerHeaders{
        constructor(init={}){super(init)}
        getSetCookie(){return Array.from(OwnerHeaders.prototype.getSetCookie.call(this))}
        *entries(){
          const iterator=OwnerHeaders.prototype.entries.call(this);
          for(const pair of iterator)yield [pair[0],pair[1]];
        }
        *keys(){for(const pair of this.entries())yield pair[0]}
        *values(){for(const pair of this.entries())yield pair[1]}
        [Symbol.iterator](){return this.entries()}
        forEach(callback,thisArg){
          if(typeof callback!=='function')
            throw new TypeError('Headers callback must be a function');
          for(const [name,value] of this.entries())
            Reflect.apply(callback,thisArg,[value,name,this]);
        }
      }
      class Request extends OwnerRequest{
        constructor(input,init){
          super(input,init);Object.setPrototypeOf(this.headers,Headers.prototype);
        }
        arrayBuffer(){
          return localPromise(Reflect.apply(requestArrayBuffer,this,[]))
            .then(localBuffer);
        }
        bytes(){return this.arrayBuffer().then(buffer=>new Uint8Array(buffer))}
        text(){return localPromise(Reflect.apply(requestText,this,[]))}
        json(){return this.text().then(text=>JSON.parse(text))}
        blob(){return localPromise(Reflect.apply(requestBlob,this,[]))}
        formData(){return localPromise(Reflect.apply(requestFormData,this,[]))}
        clone(){return new Request(Reflect.apply(requestClone,this,[]))}
      }
      let localizeResponse;
      class Response extends OwnerResponse{
        constructor(body=null,init={}){
          super(body,init);Object.setPrototypeOf(this.headers,Headers.prototype);
        }
        arrayBuffer(){
          return localPromise(Reflect.apply(responseArrayBuffer,this,[]))
            .then(localBuffer);
        }
        bytes(){return this.arrayBuffer().then(buffer=>new Uint8Array(buffer))}
        text(){return localPromise(Reflect.apply(responseText,this,[]))}
        json(){return this.text().then(text=>JSON.parse(text))}
        blob(){return localPromise(Reflect.apply(responseBlob,this,[]))}
        formData(){return localPromise(Reflect.apply(responseFormData,this,[]))}
        clone(){return localizeResponse(Reflect.apply(responseClone,this,[]))}
        static error(){return localizeResponse(OwnerResponse.error())}
        static redirect(url,status){
          return localizeResponse(OwnerResponse.redirect(url,status))
        }
        static json(data,init={}){
          init??={};
          const serialized=JSON.stringify(data);
          if(serialized===undefined)
            throw new TypeError('Response data cannot be serialized as JSON');
          const headers=new Headers(init.headers);
          if(!headers.has('content-type'))
            headers.set('content-type','application/json');
          return new Response(serialized,{...init,headers});
        }
      }
      // The worker exclusively owns these fresh transport/factory results.
      // Project their interfaces into this realm without reconstructing the
      // response, which would lose its header guard and internal status 0.
      localizeResponse=value=>{
        Object.setPrototypeOf(value,Response.prototype);
        Object.setPrototypeOf(value.headers,Headers.prototype);
        return value;
      };
      root.Headers=Headers;root.Request=Request;root.Response=Response;
      root.fetch=(...args)=>localPromise(Reflect.apply(ownerFetch,root,args))
        .then(localizeResponse);
    }
    {
      const Base=root.XMLHttpRequest,
        register=root.__tilefinchRegisterWorkerXHR,
        workerURL=root.__tilefinchWorkerScriptURL;
      delete root.__tilefinchRegisterWorkerXHR;
      delete root.__tilefinchWorkerScriptURL;
      {
        let cachedEventSource;
        Object.defineProperty(root,'EventSource',{
          configurable:true,enumerable:false,
          get(){
            if(cachedEventSource!==undefined)return cachedEventSource;
            const BaseES=Object.getPrototypeOf(root).EventSource;
            if(typeof BaseES!=='function')return undefined;
            function WorkerEventSource(url,options){
              if(!new.target)throw new TypeError('constructor requires new');
              const init=options&&typeof options==='object'
                ?Object.assign({},options,{__tilefinchBaseURL:workerURL})
                :{__tilefinchBaseURL:workerURL};
              return Reflect.construct(BaseES,[url,init],new.target);
            }
            WorkerEventSource.prototype=Object.create(BaseES.prototype);
            Object.defineProperty(WorkerEventSource.prototype,'constructor',{
              configurable:true,writable:true,value:WorkerEventSource});
            Object.defineProperty(WorkerEventSource,'name',{
              configurable:true,value:'EventSource'});
            installConstants(WorkerEventSource,[['CONNECTING',0],['OPEN',1],['CLOSED',2]]);
            cachedEventSource=WorkerEventSource;
            return cachedEventSource;
          },
          set(value){
            Object.defineProperty(root,'EventSource',{
              configurable:true,enumerable:true,writable:true,value});
          }
        });
      }
      let at=Base.prototype,responseType;
      while(at&&!responseType){
        responseType=Object.getOwnPropertyDescriptor(at,'responseType');
        at=Object.getPrototypeOf(at);
      }
      function WorkerXMLHttpRequest(){
        if(!new.target)throw new TypeError('constructor requires new');
        return register(new.target);
      }
      WorkerXMLHttpRequest.prototype=Object.create(Base.prototype);
      Object.defineProperty(WorkerXMLHttpRequest.prototype,'constructor',{
        configurable:true,writable:true,value:WorkerXMLHttpRequest});
      Object.defineProperties(WorkerXMLHttpRequest.prototype,{
        open:{configurable:true,writable:true,value:function(method,url,
            async=true){
          /* Absolute input ignores the worker's base; relative input
             against a blob: worker URL is invalid. */
          const text=String(url);
          let href;
          try{href=new URL(text,workerURL).href}
          catch(_){throw new DOMException('Invalid URL','SyntaxError')}
          return Base.prototype.open.call(this,method,href,async);
        }},
        responseType:{configurable:true,
          get(){return responseType.get.call(this)},
          set(value){
            value=String(value);
            if(value!=='document')responseType.set.call(this,value);
          }}
      });
      Object.defineProperty(WorkerXMLHttpRequest,'name',{
        configurable:true,value:'XMLHttpRequest'});
      installConstants(WorkerXMLHttpRequest,[['UNSENT',0],['OPENED',1],
        ['HEADERS_RECEIVED',2],['LOADING',3],['DONE',4]]);
      root.XMLHttpRequest=WorkerXMLHttpRequest;
    }
    /* FileReader is a lazy module: a worker whose owner could not load it
       has none, and starts anyway. */
    const BaseFileReader=root.FileReader,
      registerFileReader=root.__tilefinchRegisterWorkerFileReader;
    delete root.__tilefinchRegisterWorkerFileReader;
    if(typeof BaseFileReader==='function'){
      const Base=BaseFileReader,register=registerFileReader;
      function WorkerFileReader(...args){
        if(!new.target)throw new TypeError('constructor requires new');
        const reader=Reflect.construct(Base,args,new.target);
        register(reader);
        return reader;
      }
      WorkerFileReader.prototype=Object.create(Base.prototype);
      Object.defineProperty(WorkerFileReader.prototype,'constructor',{
        configurable:true,writable:true,value:WorkerFileReader});
      Object.defineProperty(WorkerFileReader,'name',{
        configurable:true,value:'FileReader'});
      installConstants(WorkerFileReader,[['EMPTY',0],['LOADING',1],['DONE',2]]);
      root.FileReader=WorkerFileReader;
    }
    {
      const bytesForBlob=root.__tilefinchWorkerBlobBytes;
      const textForBlob=root.__tilefinchWorkerBlobText;
      class FileReaderSync{
        readAsArrayBuffer(blob){
          const source=bytesForBlob(blob),copy=new Uint8Array(source.length);
          copy.set(source);
          return copy.buffer;
        }
        readAsText(blob,encoding='utf-8'){
          return textForBlob(blob,encoding);
        }
        readAsDataURL(blob){
          const bytes=new Uint8Array(this.readAsArrayBuffer(blob));
          let binary='';
          for(let at=0;at<bytes.length;at+=4096)
            binary+=String.fromCharCode(...bytes.slice(at,at+4096));
          return 'data:'+(blob.type||'application/octet-stream')+
            ';base64,'+btoa(binary);
        }
      }
      root.FileReaderSync=FileReaderSync;
      delete root.__tilefinchWorkerBlobBytes;
      delete root.__tilefinchWorkerBlobText;
    }
    {
      const Base=root.WebSocket,
        register=root.__tilefinchRegisterWorkerWebSocket;
      delete root.__tilefinchRegisterWorkerWebSocket;
      function WorkerWebSocket(...args){
        if(!new.target)throw new TypeError('constructor requires new');
        const socket=Reflect.construct(Base,args,new.target);
        register(socket);
        return socket;
      }
      WorkerWebSocket.prototype=Object.create(Base.prototype);
      Object.defineProperty(WorkerWebSocket.prototype,'constructor',{
        configurable:true,writable:true,value:WorkerWebSocket});
      installConstants(WorkerWebSocket,[['CONNECTING',0],['OPEN',1],
        ['CLOSING',2],['CLOSED',3]]);
      Object.defineProperty(WorkerWebSocket,'name',{
        configurable:true,value:'WebSocket'});
      root.WebSocket=WorkerWebSocket;
    }
    {
      const createNested=root.__tilefinchCreateNestedWorker,
        BasePrototype=root.__tilefinchOwnerWorkerPrototype;
      function Worker(url,options){
        if(!new.target)throw new TypeError('constructor requires new');
        const child=createNested(url,options);
        Object.setPrototypeOf(child,new.target.prototype);
        return child;
      }
      Worker.prototype=Object.create(EventTarget.prototype);
      for(const key of Reflect.ownKeys(BasePrototype)){
        if(key==='constructor')continue;
        const descriptor=Object.getOwnPropertyDescriptor(BasePrototype,key);
        try{Object.defineProperty(Worker.prototype,key,descriptor)}catch(_){}
      }
      Object.defineProperty(Worker.prototype,'constructor',{
        configurable:true,writable:true,value:Worker});
      root.Worker=Worker;
      delete root.__tilefinchCreateNestedWorker;
      delete root.__tilefinchOwnerWorkerPrototype;
    }
    {
      const ownerFactoryForWorker=root.__tilefinchGetOwnerIndexedDB,
        register=root.__tilefinchRegisterWorkerIDBRequest;
      delete root.__tilefinchGetOwnerIndexedDB;
      delete root.__tilefinchRegisterWorkerIDBRequest;
      Object.defineProperty(root,'indexedDB',{configurable:true,enumerable:false,
        get(){
          const ownerFactory=ownerFactoryForWorker(),
            LocalFactory=root.IDBFactory,
            localFactory=Object.create(LocalFactory.prototype);
          for(const name of ['open','deleteDatabase'])
            Object.defineProperty(localFactory,name,{configurable:true,
              writable:true,value:function(...args){
                const request=Reflect.apply(
                  ownerFactory[name],ownerFactory,args);
                register(request,name==='open');
                return request;
              }});
          for(const name of ['cmp','databases'])
            Object.defineProperty(localFactory,name,{configurable:true,
              writable:true,value:function(...args){
                return Reflect.apply(ownerFactory[name],ownerFactory,args);
              }});
          Object.defineProperty(root,'indexedDB',{configurable:true,
            enumerable:false,writable:true,value:localFactory});
          return localFactory;
        },
        set(value){Object.defineProperty(root,'indexedDB',{configurable:true,
          enumerable:false,writable:true,value})}
      });
    }
    {
      const ownerGPU=root.__tilefinchOwnerGPU,b=root.__tilefinchGPUBridge;
      delete root.__tilefinchOwnerGPU;
      delete root.__tilefinchGPUBridge;
      if(ownerGPU){
        const G=root.GPU,W=root.WGSLLanguageFeatures,empty=new Set(),P=root.Promise,
          resolve=P.resolve.bind(P),reject=P.reject.bind(P),
          then=Function.call.bind(P.prototype.then),
          gpu=Object.create(G.prototype),features=Object.create(W.prototype),
          brand=(value,expected)=>{
            if(value!==expected)throw new TypeError('Illegal invocation')},
          method=(holder,name,value)=>Object.defineProperty(holder,name,
            {configurable:true,enumerable:true,writable:true,value}),
          getter=(holder,name,get)=>Object.defineProperty(holder,name,
            {configurable:true,enumerable:true,get}),
          values=function values(){brand(this,features);return empty.values()},
          entries=function entries(){brand(this,features);return empty.entries()},
          has=function has(value){brand(this,features);if(typeof value==='symbol')
            throw new TypeError('Symbol is not a string');String(value);return false},
          each=function forEach(callback){brand(this,features);
            return empty.forEach(callback,arguments[1])},
          format=function getPreferredCanvasFormat(){brand(this,gpu);
            return b.gpuFormat(ownerGPU)},
          local=e=>b.typeError(e)?new TypeError(e.message):e,
          request=function requestAdapter(options={}){try{brand(this,gpu);
            const pending=resolve(b.gpu(ownerGPU,arguments.length?[options]:[]));
            return then(pending,undefined,error=>{throw local(error)})
          }catch(error){return reject(local(error))}};
        getter(W.prototype,'size',function(){brand(this,features);return 0});
        method(W.prototype,'has',has);method(W.prototype,'entries',entries);
        method(W.prototype,'values',values);method(W.prototype,'keys',values);
        Object.defineProperty(W.prototype,Symbol.iterator,{configurable:true,
          enumerable:false,writable:true,value:values});
        method(W.prototype,'forEach',each);
        getter(G.prototype,'wgslLanguageFeatures',function(){
          brand(this,gpu);return features});
        method(G.prototype,'getPreferredCanvasFormat',format);
        method(G.prototype,'requestAdapter',request);
        Object.defineProperty(root,'__tilefinchWorkerGPUFacade',{
          configurable:true,enumerable:false,writable:false,value:gpu});
      }
    }
    {
      const importScriptsOwner=root.__tilefinchImportScripts,
        moduleWorker=root.__tilefinchWorkerType==='module';
      root.importScripts=function(...urls){
        if(moduleWorker)
          throw new TypeError('importScripts is unavailable in a module Worker');
        return Reflect.apply(importScriptsOwner,root,urls);
      };
      delete root.__tilefinchImportScripts;
      delete root.__tilefinchWorkerType;
    }
    {
      class PromiseRejectionEvent extends Event{
        constructor(type,init={}){init??={};
          super(type,{cancelable:true});
          Object.defineProperties(this,{
            promise:{enumerable:true,value:init.promise},
            reason:{enumerable:true,value:init.reason}
          });
        }
      }
      const pending=new Map(),reported=[],
        scheduleRejection=root.__tilefinchScheduleWorkerTask,
        cancelRejection=root.__tilefinchCancelWorkerTask;
      delete root.__tilefinchScheduleWorkerTask;
      delete root.__tilefinchCancelWorkerTask;
      Object.defineProperty(root,'PromiseRejectionEvent',{
        configurable:true,writable:true,value:PromiseRejectionEvent});
      Object.defineProperty(root,'__tilefinchQueuePromiseRejection',{
        configurable:false,enumerable:false,writable:false,
        value(promise,reason,handled){
          let record=pending.get(promise);
          if(handled){
            if(!record)return;
            pending.delete(promise);
            if(record.reported){
              const at=reported.indexOf(promise);
              if(at>=0)reported.splice(at,1);
            }
            if(record.reported)
              scheduleRejection(()=>root.dispatchEvent(
                new PromiseRejectionEvent('rejectionhandled',{promise,reason})),0);
            else cancelRejection(record.timer);
            return;
          }
          if(record)return;
          while(pending.size>=16&&reported.length){
            const oldest=reported.shift(),oldRecord=pending.get(oldest);
            if(oldRecord&&oldRecord.reported)pending.delete(oldest);
          }
          if(pending.size>=16)return;
          record={reported:false,timer:0};
          record.timer=scheduleRejection(()=>{
            if(pending.get(promise)!==record)return;
            record.reported=true;
            reported.push(promise);
            root.dispatchEvent(new PromiseRejectionEvent(
              'unhandledrejection',{promise,reason}));
          },0);
          if(record.timer)pending.set(promise,record);
        }
      });
    }
  })()`;

  const traceMissingWorkerCapabilities =
      traceWorkerNative("worker-capability-missing") === true,
    traceWorkerLifecycle =
      traceWorkerNative("worker-lifecycle") === true,
    missingWorkerCapabilities = new Set(),
    traceMissingWorkerCapability = (operation, key) => {
      if (!traceMissingWorkerCapabilities || typeof key !== "string") return;
      const identity = operation + ":" + key;
      if (missingWorkerCapabilities.has(identity)
          || missingWorkerCapabilities.size >= 64) return;
      missingWorkerCapabilities.add(identity);
      traceWorkerNative("worker-capability-missing", {
        operation,
        name: key.slice(0, 128),
      });
    },
    traceWorkerMessage = (direction, value) => {
      traceWorkerNative(direction, value);
    },
    /* Callback state can point back to its owner. Keep those cycles on the
       owner, not in realm-rooted WeakMap values that this collector retains. */
    workerStates = workerIntrinsics.createPrivateSlot(),
    newHandlerSlots = () => ({
      message: { value: null, wrapper: null },
      error: { value: null, wrapper: null },
      messageerror: { value: null, wrapper: null },
      languagechange: { value: null, wrapper: null },
      offline: { value: null, wrapper: null },
      online: { value: null, wrapper: null },
      rejectionhandled: { value: null, wrapper: null },
      unhandledrejection: { value: null, wrapper: null },
    }),
    setEventHandler = (target, slots, type, value, globalError = false) => {
      const slot = slots[type],
        callback = typeof value === "function" ? value : null;
      if (callback === slot.value) return;
      slot.value = callback;
      if (callback !== null && slot.wrapper === null) {
        /* Event-handler attributes occupy one stable position in the event
           listener list. Replacing a non-null handler preserves that position;
           clearing and later restoring it registers a new position. */
        slot.wrapper = function (event) {
          const current = slot.value;
          if (typeof current !== "function") return;
          if (!globalError)
            return workerIntrinsics.apply(current, target, [event]);
          const handled = workerIntrinsics.apply(current, target, [
            event.message,
            event.filename,
            event.lineno,
            event.colno,
            event.error,
          ]);
          /* WorkerGlobalScope.onerror uses the legacy five-argument handler;
             returning true suppresses propagation to the owning Worker. */
          if (handled === true) event.preventDefault();
          return handled;
        };
        addListener(target, type, slot.wrapper, false);
      } else if (callback === null && slot.wrapper !== null) {
        removeListener(target, type, slot.wrapper, false);
        slot.wrapper = null;
      }
    },
    workerValueShape = (value) => {
      if (value === null) return { type: "null" };
      const type = typeof value;
      if (type !== "object") return { type };
      const tag = Object.prototype.toString.call(value),
        keys = Reflect.ownKeys(value).filter(key => typeof key === "string")
          .slice(0, 32),
        fields = [];
      for (const key of keys) {
        const descriptor = Object.getOwnPropertyDescriptor(value, key);
        fields.push([
          key.slice(0, 64),
          descriptor && "value" in descriptor
            ? descriptor.value === null ? "null" : typeof descriptor.value
            : "accessor",
        ]);
      }
      return { type, tag, keys: fields, truncated: keys.length >= 32 };
    },
    reportOwnerListenerError = (state, type, error, item, list) => {
      const handler = state.handlers[type]?.wrapper;
      traceWorkerMessage("owner-listener-error", {
        type: String(type),
        handler: item?.callback === handler,
        ordinal: list.indexOf(item),
        listeners: list.length,
        once: !!item?.once,
        active: !!item?.active,
        signal: !!item?.signal,
        message: String((error && error.message) || error),
        stack: workerIntrinsics.slice(
          trustedString((error && error.stack) || ""), 0, 4096),
      });
      /* Safe companion trace: property names and types only, never challenge
         values or signed payloads. This can remain enabled while diagnosing
         a live worker without retaining its telemetry. */
      traceWorkerMessage("owner-listener-error-shape", {
        message: String((error && error.message) || error),
        eventType: String(type),
        handler: item?.callback === handler,
        ordinal: list.indexOf(item),
        listeners: list.length,
        once: !!item?.once,
        capture: !!item?.capture,
        callbackType: typeof item?.callback,
        shape: workerValueShape(state.dispatchMessageData),
        targetIsWorker: state.dispatchEvent?.target === state.dispatchOwner,
        currentTargetIsWorker:
          state.dispatchEvent?.currentTarget === state.dispatchOwner,
        active: !!state.active,
        started: state.startTimer === 0,
        closing: !!state.closing,
        realm: !!state.realm,
      });
    },
    emitWorker = (owner, type, event = {}, complete = null) => {
      const state = workerStates.get(owner);
      if (!state || !state.active) return;
      if (!isEvent(event)) event = createEvent(type);
      if (type === "message")
        traceWorkerMessage("deliver-to-owner", event.data);
      globalThis.__tilefinchPrepareEvent(event, owner, [owner]);
      const es = eventState(event);
      es.currentTarget = owner;
      es.eventPhase = 2;
      state.dispatchType = type;
      state.dispatchMessageData = type === "message" ? event.data : undefined;
      state.dispatchOwner = owner;
      state.dispatchEvent = event;
      let eventFinished = false;
      const finish = () => {
        if (eventFinished) return;
        eventFinished = true;
        state.dispatchMessageData = undefined;
        state.dispatchOwner = null;
        state.dispatchEvent = null;
        globalThis.__tilefinchFinishEventDispatch(event);
        globalThis.__tilefinchRecordEvent();
        if (typeof complete === "function") complete();
      };
      if (type === "message") {
        try {
          if (!es.stopped)
            invokeEventTargetCheckpointed(
              owner,
              event,
              2,
              state.errorObserver,
              null,
              finish,
            );
          else finish();
        } catch (error) {
          finish();
          throw error;
        }
        return true;
      }
      try {
        if (!es.stopped) {
          globalThis.__tilefinchInvokeEventTarget(
            owner, event, true, 2, state.errorObserver);
          if (!es.stopped)
            globalThis.__tilefinchInvokeEventTarget(
              owner, event, false, 2, state.errorObserver);
        }
      } finally {
        finish();
      }
      return !event.defaultPrevented;
    },
    workerErrorEvent = (error, url, exposeError = false) =>
      trustedEvent(createEvent("error", {
        cancelable: true,
        message: String((error && error.message) || error),
        filename: String(url || ""),
        lineno: 0,
        colno: 0,
        /* The creator does not receive a cross-realm exception object. */
        error: exposeError ? error : null,
      }, "ErrorEvent")),
    dispatchWorkerGlobalError = (state, error, url) => {
      if (!state || !state.active || !state.scope) return false;
      const event = workerErrorEvent(error, url, true),
        es = eventState(event),
        target = state.scope;
      globalThis.__tilefinchPrepareEvent(event, target, [target]);
      try {
        if (!es.stopped) {
          globalThis.__tilefinchInvokeEventTarget(
            target, event, true, 2);
          if (!es.stopped)
            globalThis.__tilefinchInvokeEventTarget(
              target, event, false, 2);
        }
      } finally {
        globalThis.__tilefinchFinishEventDispatch(event);
        globalThis.__tilefinchRecordEvent();
      }
      return event.defaultPrevented;
    },
    reportWorkerError = (owner, error, url) => {
      /* The owner's error listener may itself throw and replace the useful
         diagnostic.  Reuse the validation-only native trace seam to retain
         the originating Worker exception without exposing it to page code. */
      traceWorkerMessage("worker-error", {
        message: String((error && error.message) || error),
        stack: String((error && error.stack) || "").slice(0, 4096),
      });
      const state = workerStates.get(owner);
      if (dispatchWorkerGlobalError(state, error, url)) return;
      if (emitWorker(owner, "error", workerErrorEvent(error, url)))
        globalThis.__tilefinchReportUncaught(error, "worker");
    },
    workerPerformanceStates = workerIntrinsics.createPrivateSlot(),
    workerPerformanceEntryTypes = Object.freeze([
      "mark", "measure", "resource",
    ]),
    workerPerformanceObserverStates = workerIntrinsics.createPrivateSlot(),
    deferredWorkerPerformanceObservers = new Set(),
    /* Entries stay until cleared while memory lasts; then the oldest go. */
    workerPerformanceRoom = (count) => (count & 127) || !count
      || (count < 8192 && share.mayGrow(count)),
    workerPerformanceMarkTime = (state, name) => {
      name = String(name);
      for (let at = state.entries.length - 1; at >= 0; at--) {
        const entry = state.entries[at];
        if (entry.entryType === "mark" && entry.name === name)
          return entry.startTime;
      }
      throw new DOMException("The mark " + name + " does not exist", "SyntaxError");
    },
    sortWorkerPerformanceEntries = entries => entries.slice().sort(
      (left, right) => left.startTime - right.startTime),
    appendWorkerPerformanceEntry = (performance, entry) => {
      const state = workerPerformanceStates.get(performance);
      if (!state) throw new TypeError("Illegal invocation");
      if (!workerPerformanceRoom(state.entries.length))
        state.entries.shift();
      state.entries.push(entry);
      for (const observer of state.observers) {
        const observerState = workerPerformanceObserverStates.get(observer);
        if (!observerState || !observerState.types.has(entry.entryType)) continue;
        if (!workerPerformanceRoom(observerState.records.length)) {
          observerState.records.shift();
          observerState.dropped++;
        }
        observerState.records.push(entry);
        observerState.schedule();
      }
      return entry;
    },
    WorkerPerformance = class Performance extends EventTarget {
      constructor() { super(); throw new TypeError("Illegal constructor"); }
      get timeOrigin() {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        return state.timeOrigin;
      }
      now() {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        return state.clock.now();
      }
      mark(name, options = {}) {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        const start = options.startTime === undefined
          ? this.now() : Number(options.startTime);
        if (!Number.isFinite(start) || start < 0)
          throw new TypeError("startTime must be a finite nonnegative number");
        const entry = new PerformanceEntryCtor(String(name), "mark", start, 0);
        entry.detail = options.detail;
        return appendWorkerPerformanceEntry(this, entry);
      }
      measure(name, startOrOptions = undefined, endMark = undefined) {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        const timestamp = value => typeof value === "string"
          ? workerPerformanceMarkTime(state, value) : Number(value);
        let start = 0, end, detail;
        if (typeof startOrOptions === "object" && startOrOptions !== null) {
          const hasStart = startOrOptions.start !== undefined,
            hasEnd = startOrOptions.end !== undefined,
            hasDuration = startOrOptions.duration !== undefined;
          if ((hasStart && hasEnd && hasDuration) || (!hasStart && !hasEnd))
            throw new TypeError("Invalid measure options");
          start = hasStart ? timestamp(startOrOptions.start) : NaN;
          end = hasEnd ? timestamp(startOrOptions.end) : NaN;
          const duration = hasDuration ? Number(startOrOptions.duration) : NaN;
          if (hasDuration && !Number.isFinite(duration))
            throw new TypeError("duration must be finite");
          if (!hasStart) start = end - duration;
          else if (!hasEnd) end = hasDuration ? start + duration : this.now();
          detail = startOrOptions.detail;
        } else {
          if (startOrOptions !== undefined) start = timestamp(startOrOptions);
          end = endMark !== undefined ? timestamp(endMark) : this.now();
        }
        if (!Number.isFinite(start) || !Number.isFinite(end))
          throw new TypeError("measure timestamps must be finite");
        const entry = new PerformanceEntryCtor(
          String(name), "measure", start, Math.max(0, end - start));
        entry.detail = detail;
        return appendWorkerPerformanceEntry(this, entry);
      }
      getEntries() {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        return sortWorkerPerformanceEntries(state.entries);
      }
      getEntriesByType(type) {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        type = String(type);
        return sortWorkerPerformanceEntries(
          state.entries.filter(entry => entry.entryType === type));
      }
      getEntriesByName(name, type = undefined) {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        name = String(name);
        if (type !== undefined) type = String(type);
        return sortWorkerPerformanceEntries(state.entries.filter(
          entry => entry.name === name &&
            (type === undefined || entry.entryType === type)));
      }
      clearMarks(name) {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        if (name !== undefined) name = String(name);
        for (let at = state.entries.length - 1; at >= 0; at--)
          if (state.entries[at].entryType === "mark" &&
              (name === undefined || state.entries[at].name === name))
            state.entries.splice(at, 1);
      }
      clearMeasures(name) {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        if (name !== undefined) name = String(name);
        for (let at = state.entries.length - 1; at >= 0; at--)
          if (state.entries[at].entryType === "measure" &&
              (name === undefined || state.entries[at].name === name))
            state.entries.splice(at, 1);
      }
      clearResourceTimings() {
        const state = workerPerformanceStates.get(this);
        if (!state) throw new TypeError("Illegal invocation");
        for (let at = state.entries.length - 1; at >= 0; at--)
          if (state.entries[at].entryType === "resource")
            state.entries.splice(at, 1);
      }
      setResourceTimingBufferSize() {}
      toJSON() { return { timeOrigin: this.timeOrigin }; }
    },
    createDedicatedWorkerPerformance = () => {
      const value = Object.create(WorkerPerformance.prototype),
        clock = createWorkerPerformance();
      workerPerformanceStates.set(value, {
        timeOrigin: clock.timeOrigin,
        clock,
        entries: [],
        observers: new Set(),
      });
      return value;
    };
  if (!__tilefinchTimerCapacity[2]) __tilefinchTimerCapacity[2] = () => {
    for (const observerState of deferredWorkerPerformanceObservers)
      observerState.schedule();
  };
  defineProperty(WorkerPerformance.prototype, Symbol.toStringTag, {
    configurable: true,
    value: "Performance",
  });
  markNative(WorkerPerformance);
  for (const key of ownKeys(WorkerPerformance.prototype)) {
    const descriptor = getOwnPropertyDescriptor(
      WorkerPerformance.prototype, key,
    );
    markNative(descriptor?.value);
    markNative(descriptor?.get);
    markNative(descriptor?.set);
  }
  /* A page may run two; more need room for a realm and its script, up to
     native's SCRIPT_WORKER_REALM_LIMIT. */
  const workerRealmKilobytes = 256,
    mayStartWorker = () => activeWorkers < 2
      || (activeWorkers < 16 && share.mayGrow(workerRealmKilobytes));
  let activeWorkers = 0, nextWorkerId = 1;
  const workerProgressClock = createWorkerPerformance(),
    workerProgress = {
      starts: 0, startCompletions: 0, startFailures: 0,
      constructorOptionArguments: 0,
      timerCallbacks: 0, pendingTimers: 0,
      inboundQueued: 0, inboundDelivered: 0, inboundDropped: 0,
      outboundQueued: 0, outboundDelivered: 0, outboundDropped: 0,
      outboundDroppedInactive: 0, outboundDroppedQueue: 0,
      inboundTransferArguments: 0, outboundTransferArguments: 0,
      opfsReadScratchBytes: 0, opfsReadCloneBytes: 0,
      terminations: 0, lastId: 0, lastTerminationReason: 0,
      lastTaskMs: 0,
    };
  //#if TEST_PROBES
  /* Host-test counters (test-probe realms only). */
  if (globalThis.__tilefinchTestProbes && globalThis.__tilefinchRootCensus) {
    const workerProgressProperties = {
      workers: () => activeWorkers,
      workerStarts: () => workerProgress.starts,
      workerStartCompletions: () => workerProgress.startCompletions,
      workerStartFailures: () => workerProgress.startFailures,
      workerConstructorOptionArguments: () =>
        workerProgress.constructorOptionArguments,
      workerTimerCallbacks: () => workerProgress.timerCallbacks,
      workerPendingTimers: () => workerProgress.pendingTimers,
      workerInboundQueued: () => workerProgress.inboundQueued,
      workerInboundDelivered: () => workerProgress.inboundDelivered,
      workerInboundDropped: () => workerProgress.inboundDropped,
      workerOutboundQueued: () => workerProgress.outboundQueued,
      workerOutboundDelivered: () => workerProgress.outboundDelivered,
      workerOutboundDropped: () => workerProgress.outboundDropped,
      workerOutboundDroppedInactive: () =>
        workerProgress.outboundDroppedInactive,
      workerOutboundDroppedQueue: () => workerProgress.outboundDroppedQueue,
      workerInboundTransferArguments: () =>
        workerProgress.inboundTransferArguments,
      workerOutboundTransferArguments: () =>
        workerProgress.outboundTransferArguments,
      workerOpfsReadScratchBytes: () => workerProgress.opfsReadScratchBytes,
      workerOpfsReadCloneBytes: () => workerProgress.opfsReadCloneBytes,
      workerTerminations: () => workerProgress.terminations,
      workerLastId: () => workerProgress.lastId,
      workerLastTerminationReason: () => workerProgress.lastTerminationReason,
      workerLastTaskMs: () => workerProgress.lastTaskMs,
    };
    for (const key of Object.keys(workerProgressProperties))
      defineProperty(globalThis.__tilefinchRootCensus, key, {
        get: workerProgressProperties[key],
      });
  }
  //#endif
  globalThis.Worker = class Worker extends EventTarget {
    constructor(url, options = undefined) {
      super();
      if (arguments.length > 1) workerProgress.constructorOptionArguments++;
      /* WebIDL string conversion is observable author code.  Snapshot it once
         and bind Blob lookup, CSP admission, location and diagnostics to that
         exact value so a stateful toString() cannot split validation from
         use. */
      const workerReference = trustedString(url),
        workerURL = new URL(
          workerReference, document.baseURI || workerCreatorURL).href,
        workerOptions = options == null ? null : options,
        workerName = workerOptions == null || workerOptions.name === undefined
          ? "" : trustedString(workerOptions.name),
        workerType = workerOptions == null || workerOptions.type === undefined
          ? "classic" : trustedString(workerOptions.type),
        workerCredentials =
          workerOptions == null || workerOptions.credentials === undefined
            ? "same-origin" : trustedString(workerOptions.credentials),
        blob = blobForURL(workerURL),
        networkWorker = !blob && /^https?:/.test(workerURL);
      if (workerType !== "classic" && workerType !== "module")
        throw new TypeError("unsupported Worker type");
      if (!["omit", "same-origin", "include"].includes(workerCredentials))
        throw new TypeError("unsupported Worker credentials mode");
      if (!blob && !networkWorker)
        throw new DOMException("Invalid Worker URL", "SyntaxError");
      const workerLocationURL = new URL(workerURL);
      if (networkWorker
          && (workerOrigin === "null" || workerLocationURL._origin !== workerOrigin))
        throw new DOMException(
          "Script at '" + workerURL + "' cannot be accessed from origin '" +
            workerOrigin + "'",
          "SecurityError",
        );
      if (!mayStartWorker()) {
        /* As when its script does not load: the page hears of it later. */
        workerStates.set(this, { active: false, handlers: newHandlerSlots() });
        scheduleTask(() => reportWorkerError(
          this, new RangeError("Too many workers"), workerURL));
        return;
      }
      activeWorkers++;
      workerProgress.starts++;
      let state = null;
      try {
      const owner = this,
        WorkerGlobalScope = class WorkerGlobalScope extends EventTarget {
          constructor() {
            super();
            throw new TypeError("Illegal constructor");
          }
        },
        DedicatedWorkerGlobalScope = class DedicatedWorkerGlobalScope
          extends WorkerGlobalScope {
          constructor() {
            super();
          }
        },
        WorkerNavigator = class WorkerNavigator {
          constructor() { throw new TypeError("Illegal constructor"); }
          get userAgent() { return String(ownerNavigator.userAgent || ""); }
          get language() { return String(ownerNavigator.language || ""); }
          get languages() { return workerLanguages; }
          get platform() { return String(ownerNavigator.platform || ""); }
          get onLine() { return !!ownerNavigator.onLine; }
          get productSub() { return String(ownerNavigator.productSub || ""); }
          get vendor() { return String(ownerNavigator.vendor || ""); }
          get vendorSub() { return String(ownerNavigator.vendorSub || ""); }
          get hardwareConcurrency() {
            return Math.max(1, Number(ownerNavigator.hardwareConcurrency) || 1);
          }
          get deviceMemory() {
            return Number(ownerNavigator.deviceMemory) || 0.25;
          }
          get userAgentData() { return ownerNavigator.userAgentData; }
          get connection() { return ownerNavigator.connection; }
          get permissions() { return ownerNavigator.permissions; }
          get storage() { return ownerNavigator.storage; }
          get gpu() { return ownerNavigator.gpu; }
        },
        WorkerLocation = class WorkerLocation {
          constructor() { throw new TypeError("Illegal constructor"); }
        },
        scope = Object.create(DedicatedWorkerGlobalScope.prototype);
      let workerNavigator = null, workerLocation = null,
        workerUAData = null, workerPermissions = null,
        workerStorage = null, workerGPU = null,
        workerOpfsOwners = null, workerOpfsFacades = null,
        workerOpfsPrototypesReady = false;
      Object.defineProperties(WorkerGlobalScope.prototype, {
        self: {
          configurable: true,
          enumerable: true,
          get() {
            if (this !== state.scope && this !== scope)
              throw new TypeError("Illegal invocation");
            return this;
          },
        },
        origin: {
          configurable: true,
          enumerable: true,
          get() { return workerOrigin; },
        },
        isSecureContext: {
          configurable: true,
          enumerable: true,
          get() { return workerSecureContext; },
        },
      });
        state = {
          id: nextWorkerId++,
          active: true,
          startTimer: 0,
          startupInbound: [],
          handlers: newHandlerSlots(),
          scopeHandlers: newHandlerSlots(),
          timers: new Set(),
          xhrs: new Set(),
          fileReaders: new Set(),
          webSockets: new Set(),
          idbConnections: new Set(),
          opfsWriters: new Set(),
          children: new Set(),
          scope: null,
          crypto: null,
          dispatchType: "",
          dispatchOwner: null,
          dispatchEvent: null,
          errorObserver: null,
          scopeErrorObserver: null,
      };
      state.errorObserver = (error, item, list) =>
        reportOwnerListenerError(
          state, state.dispatchType, error, item, list);
      /* Exceptions from browser-invoked Worker-global listeners are reported
         through the Worker error lifecycle, not the owner Window's generic
         event-listener exception path. Returning true tells the shared event
         dispatcher that this observer has assumed reporting responsibility. */
      state.scopeErrorObserver = error => {
        reportWorkerError(owner, error, workerURL);
        return true;
      };
      Object.defineProperty(WorkerGlobalScope.prototype, Symbol.toStringTag, {
        configurable: true,
        value: "WorkerGlobalScope",
      });
      Object.defineProperty(
        DedicatedWorkerGlobalScope.prototype,
        Symbol.toStringTag,
        { configurable: true, value: "DedicatedWorkerGlobalScope" },
      );
      Object.defineProperty(DedicatedWorkerGlobalScope.prototype, "name", {
        configurable: true,
        enumerable: true,
        get() {
          if (this !== state.scope && this !== scope)
            throw new TypeError("Illegal invocation");
          return workerName;
        },
        /* HTML marks this readonly attribute [Replaceable]. Assignment
           shadows the getter only on this worker-global object. */
        set(value) {
          if (this !== state.scope && this !== scope)
            throw new TypeError("Illegal invocation");
          Object.defineProperty(this, "name", {
            configurable: true,
            enumerable: true,
            writable: true,
            value,
          });
        },
      });
      Object.defineProperty(WorkerNavigator.prototype, Symbol.toStringTag, {
        configurable: true,
        value: "WorkerNavigator",
      });
      Object.defineProperty(WorkerLocation.prototype, Symbol.toStringTag, {
        configurable: true,
        value: "WorkerLocation",
      });
      for (const constructor of [
        WorkerGlobalScope,
        DedicatedWorkerGlobalScope,
        WorkerNavigator,
        WorkerLocation,
      ]) {
        markNative(constructor);
        for (const key of Reflect.ownKeys(constructor.prototype)) {
          const descriptor = Object.getOwnPropertyDescriptor(
            constructor.prototype,
            key,
          );
          markNative(descriptor?.value);
          markNative(descriptor?.get);
          markNative(descriptor?.set);
        }
      }
      workerStates.set(this, state);
      scope.WorkerGlobalScope = WorkerGlobalScope;
      scope.DedicatedWorkerGlobalScope = DedicatedWorkerGlobalScope;
      scope.WorkerNavigator = WorkerNavigator;
      scope.WorkerLocation = WorkerLocation;
      scope.postMessage = function (value) {
        requireMessage(arguments.length, "DedicatedWorkerGlobalScope");
        if (!state.active) return;
        if (arguments.length > 1) workerProgress.outboundTransferArguments++;
        traceWorkerMessage("worker-to-owner", value);
        const ports = [];
        let copied;
        /* Reserve delivery before serialization can detach buffers/ports or
           invoke a getter that fills the wheel. Nothing runs before this
           worker task returns; cloning failure cancels the reservation. */
        const queued = scheduleTask(() => {
          let deliveryFinished = false;
          const finishDelivery = (delivered) => {
            if (deliveryFinished) return;
            deliveryFinished = true;
            if (delivered) workerProgress.outboundDelivered++;
            else {
              workerProgress.outboundDropped++;
              workerProgress.outboundDroppedInactive++;
            }
            workerProgress.lastId = state.id;
            workerProgress.lastTaskMs = workerProgressClock.now();
            state.outboundPending--;
            finishWorkerClose(state);
          };
          try {
            const delivered = emitWorker(
              owner,
              "message",
              trustedEvent(createMessageEvent(
                "message", copied, "", null, ports)),
              () => finishDelivery(true),
            ) !== undefined;
            if (!delivered) finishDelivery(false);
          } catch (error) {
            finishDelivery(false);
            throw error;
          }
        });
        if (!queued) {
          workerProgress.outboundDropped++;
          workerProgress.outboundDroppedQueue++;
          throw new DOMException(
            "Worker message task quota exceeded", "QuotaExceededError");
        }
        state.outboundPending = (state.outboundPending || 0) + 1;
        try {
          const transferOrOptions = arguments[1],
            transfer = transferOrOptions &&
                typeof transferOrOptions === "object" &&
                !Array.isArray(transferOrOptions) &&
                "transfer" in transferOrOptions
              ? transferOrOptions.transfer : transferOrOptions;
          copied = cloneWorkerValue(
            value, workerCloneIntrinsics.owner, transfer, ports);
        } catch (error) {
          cancelTimer(queued);
          state.outboundPending--;
          finishWorkerClose(state);
          throw error;
        }
        workerProgress.outboundQueued++;
        workerProgress.lastId = state.id;
      };
      /* The worker realm shares the owner's EventTarget.prototype; the
         owner page's patches to it must not see the worker's listeners.
         A bare addEventListener(...) call has no receiver: Web IDL uses
         the global then, which is where worker messages are dispatched. */
      scope.addEventListener = function (type, callback, options = false) {
        return addListener(this ?? state.scope, type, callback, options);
      };
      scope.removeEventListener = function (type, callback, options = false) {
        return removeListener(this ?? state.scope, type, callback, options);
      };
      scope.dispatchEvent = function (event) {
        return dispatch(this ?? state.scope, event);
      };
      Object.defineProperties(scope, {
        onmessage: {
          configurable: true,
          get() { return state.scopeHandlers.message.value; },
          set(value) {
            setEventHandler(
              state.scope || scope, state.scopeHandlers, "message", value);
          },
        },
        onmessageerror: {
          configurable: true,
          get() { return state.scopeHandlers.messageerror.value; },
          set(value) {
            setEventHandler(
              state.scope || scope, state.scopeHandlers,
              "messageerror", value);
          },
        },
        onerror: {
          configurable: true,
          get() { return state.scopeHandlers.error.value; },
          set(value) {
            setEventHandler(
              state.scope || scope, state.scopeHandlers, "error", value, true);
          },
        },
      });
      for (const type of [
        "languagechange", "offline", "online",
        "rejectionhandled", "unhandledrejection",
      ]) {
        Object.defineProperty(scope, "on" + type, {
          configurable: true,
          enumerable: true,
          get() { return state.scopeHandlers[type].value; },
          set(value) {
            setEventHandler(
              state.scope || scope, state.scopeHandlers, type, value);
          },
        });
      }
      scope.crypto = state.crypto = createWorkerCrypto();
      scope.performance = createDedicatedWorkerPerformance();
      state.performanceObservers = workerPerformanceStates.get(scope.performance).observers;
      scope.Performance = WorkerPerformance;
      /* Navigation and paint entries belong to Window, not a dedicated
         worker. Keep both the entry buffer and observers local to this
         DedicatedWorkerGlobalScope rather than aliasing the Window timeline. */
      scope.PerformanceObserver = class PerformanceObserver {
        constructor(callback) {
          if (typeof callback !== "function")
            throw new TypeError("callback required");
          const observer = this,
            observerState = {
              callback,
              types: new Set(),
              records: [],
              pending: false,
              dropped: 0,
              schedule() {
                if (observerState.pending || !observerState.records.length)
                  return;
                try {
                  observerState.pending = !!scheduleWorkerTimer(() => {
                    observerState.pending = false;
                    if (!state.active || state.closing ||
                        !observerState.records.length) return;
                    const records = observerState.records.splice(0),
                      dropped = observerState.dropped;
                    observerState.dropped = 0;
                    try {
                      observerState.callback(
                        new PerformanceObserverEntryListCtor(records),
                        observer,
                        { droppedEntriesCount: dropped },
                      );
                    } catch (error) {
                      reportWorkerError(owner, error, workerURL);
                    }
                  }, 0, false, [], true);
                } finally {
                  if (observerState.pending) deferredWorkerPerformanceObservers.delete(observerState);
                  else {
                    deferredWorkerPerformanceObservers.add(observerState);
                    __tilefinchTimerCapacity[4] |= 1 << 2;
                  }
                }
              },
            };
          workerPerformanceObserverStates.set(this, observerState);
        }
        observe(options = {}) {
          const observerState = workerPerformanceObserverStates.get(this),
            performanceState = workerPerformanceStates.get(scope.performance);
          if (!observerState || !performanceState)
            throw new TypeError("Illegal invocation");
          options = Object(options);
          const hasEntryTypes = options.entryTypes !== undefined,
            hasType = options.type !== undefined;
          if (hasEntryTypes === hasType)
            throw new TypeError("Specify entryTypes or type");
          const requested = hasType
              ? [String(options.type)]
              : Array.from(options.entryTypes, String),
            types = new Set(requested.filter(type =>
              workerPerformanceEntryTypes.includes(type)));
          if (!performanceState.observers.has(this) &&
              !workerPerformanceRoom(performanceState.observers.size << 5))
            throw new RangeError("PerformanceObserver quota exceeded");
          observerState.types = types;
          performanceState.observers.add(this);
          if (hasType && options.buffered && types.has(requested[0])) {
            for (const entry of performanceState.entries) {
              if (entry.entryType !== requested[0]) continue;
              if (!workerPerformanceRoom(observerState.records.length)) {
                observerState.records.shift();
                observerState.dropped++;
              }
              observerState.records.push(entry);
            }
            observerState.schedule();
          }
        }
        disconnect() {
          const observerState = workerPerformanceObserverStates.get(this),
            performanceState = workerPerformanceStates.get(scope.performance);
          if (!observerState || !performanceState)
            throw new TypeError("Illegal invocation");
          deferredWorkerPerformanceObservers.delete(observerState);
          observerState.types.clear();
          observerState.records.length = 0;
          observerState.pending = false;
          observerState.dropped = 0;
          performanceState.observers.delete(this);
        }
        takeRecords() {
          const observerState = workerPerformanceObserverStates.get(this);
          if (!observerState) throw new TypeError("Illegal invocation");
          return sortWorkerPerformanceEntries(
            observerState.records.splice(0));
        }
      };
      Object.defineProperty(
        scope.PerformanceObserver, "supportedEntryTypes",
        { value: workerPerformanceEntryTypes, enumerable: true },
      );
      Object.defineProperty(
        scope.PerformanceObserver.prototype, Symbol.toStringTag,
        { configurable: true, value: "PerformanceObserver" },
      );
      markNative(scope.PerformanceObserver);
      for (const key of Reflect.ownKeys(scope.PerformanceObserver.prototype)) {
        const descriptor = Object.getOwnPropertyDescriptor(
          scope.PerformanceObserver.prototype, key);
        markNative(descriptor?.value);
      }
      scope.crossOriginIsolated = false;
      const scheduleWorkerTimer = (callback, delay, repeat, args, internal = false) => {
          if (typeof callback !== "function") {
            const source = trustedString(callback);
            callback = () => runWorkerNative(
              state.realm, source, workerURL, 4);
            args = [];
          }
          let id = 0;
          const invoke = () => {
            if (!repeat && state.timers.delete(id))
              workerProgress.pendingTimers--;
            if (!state.active || state.closing) return;
            if (traceWorkerLifecycle)
              traceWorkerNative("worker-lifecycle", {
                stage: "timer-fire", id: state.id, repeat,
                at: workerProgressClock.now(),
              });
            workerProgress.timerCallbacks++;
            workerProgress.lastId = state.id;
            workerProgress.lastTaskMs = workerProgressClock.now();
            try {
              workerIntrinsics.apply(callback, state.scope, args);
            } catch (error) {
              reportWorkerError(owner, error, workerURL);
            }
          };
          const normalizedDelay = normalizeTimerDelay(delay);
          id = internal ? scheduleTask(invoke, normalizedDelay)
            : scheduleOwnedTimer(state.timers, invoke, normalizedDelay, repeat);
          if (id) {
            state.timers.add(id);
            workerProgress.pendingTimers++;
            if (traceWorkerLifecycle) {
              const at = workerProgressClock.now();
              traceWorkerNative("worker-lifecycle", {
                stage: "timer-schedule", id: state.id, repeat,
                delay: normalizedDelay, at,
                due: at + Math.max(0, normalizedDelay),
              });
            }
          }
          return id;
        },
        clearWorkerTimer = (id, internal = false) => {
          const timerId = Number(id);
          /* HTML timers are isolated by global object.  The worker uses the
             owner's scheduler underneath, so never forward an identifier
             until this worker has proved it owns that timer. */
          if (state.timers.has(timerId)
              && cancelTimer(timerId, internal ? 0 : state.timers)) {
            state.timers.delete(timerId);
            workerProgress.pendingTimers--;
            if (traceWorkerLifecycle)
              traceWorkerNative("worker-lifecycle", {
                stage: "timer-clear", id: state.id,
                at: workerProgressClock.now(),
              });
          }
        };
      const setTimeout = (handler, timeout = 0, ...args) =>
          scheduleWorkerTimer(handler, timeout, false, args),
        setInterval = (handler, timeout = 0, ...args) =>
          scheduleWorkerTimer(handler, timeout, true, args),
        clearTimeout = (id = 0) => clearWorkerTimer(id),
        clearInterval = (id = 0) => clearWorkerTimer(id);
      scope.setTimeout = setTimeout;
      scope.setInterval = setInterval;
      scope.clearTimeout = clearTimeout;
      scope.clearInterval = clearInterval;
      scope.__tilefinchScheduleWorkerTask = (callback, delay = 0) =>
        scheduleWorkerTimer(callback, delay, false, [], true);
      scope.__tilefinchCancelWorkerTask = (id) => clearWorkerTimer(id, true);
      scope.TextEncoder = TextEncoder;
      scope.TextDecoder = TextDecoder;
      scope.Blob = Blob;
      scope.URL = URL;
      scope.URLSearchParams = URLSearchParams;
      scope.Headers = Headers;
      const OwnerRequest = Request,
        WorkerRequest = class Request extends OwnerRequest {
          constructor(input, init) {
            /* A Worker has its own API base URL.  In particular a relative
               URL cannot be resolved against a blob: worker URL; it must not
               silently inherit the owning document's base URL. */
            if (!(input instanceof OwnerRequest))
              input = new URL(trustedString(input), workerURL).href;
            super(input, init);
          }
        };
      scope.Request = WorkerRequest;
      scope.Response = Response;
      /* Every worker fetch is tied to the worker's lifetime: terminate() and
         close() abort it. An author-supplied signal still aborts it too. */
      state.abortController = new AbortController();
      scope.fetch = (input, init) => {
        if (!state.active || !state.abortController)
          return Promise.reject(
            new DOMException("Worker is terminated", "InvalidStateError"),
          );
        let sourceRequest;
        try {
          /* Fetch reports Request-construction failures by rejecting its
             returned promise, rather than throwing them synchronously. */
          sourceRequest = new WorkerRequest(input, init);
        } catch (error) {
          return Promise.reject(error);
        }
        const authorSignal = sourceRequest.signal,
          controller = new AbortController(),
          abort = () =>
            abortWith(controller,
              authorSignal && authorSignal.aborted
                ? authorSignal.reason
                : state.abortController
                  ? signalReason(controllerSignal(state.abortController))
                  : undefined,
            );
        /* The lifetime signal below is the browser's own, so it listens
           through the captured pair. authorSignal is not: it is read through
           the Request's public signal getter, so it is whatever the worker's
           script left there, and it is followed through that object's own
           addEventListener and removeEventListener, on purpose. A page that
           patches those only changes whether its own fetch aborts. */
        if (authorSignal) {
          if (authorSignal.aborted) abort();
          else authorSignal.addEventListener("abort", abort, { once: true });
        }
        const lifetimeSignal = controllerSignal(state.abortController);
        addListener(lifetimeSignal, "abort", abort, { once: true });
        const cleanup = () => {
            removeListener(lifetimeSignal, "abort", abort);
            if (authorSignal)
              authorSignal.removeEventListener("abort", abort);
          },
          recordFetch = (name, start, response) => {
            const end = scope.performance.now();
            appendWorkerPerformanceEntry(
              scope.performance,
              new PerformanceResourceTimingCtor(name, "fetch", {
                startTime: start,
                responseEnd: end,
                responseStatus: Number(response?.status) || 0,
                contentType: response?.headers?.get("content-type") || "",
              }),
            );
          };
        try {
          /* The first construction snapshots all observable input/init
             conversions.  This clone only substitutes the combined author
             and lifetime signal, preserving that exact URL and request. */
          const request = new WorkerRequest(sourceRequest, {
              signal: controllerSignal(controller),
            }),
            timingName = request.url,
            timingStart = scope.performance.now();
          return fetchForWorker(request).then(
            value => {
              cleanup();
              recordFetch(timingName, timingStart, value);
              return value;
            },
            error => {
              cleanup();
              recordFetch(timingName, timingStart, null);
              throw error;
            },
          );
        } catch (error) { cleanup(); return Promise.reject(error); }
      };
      scope.atob = atob;
      scope.btoa = btoa;
      scope.structuredClone = (value, options = undefined) =>
        cloneWorkerValue(
          value, state.cloneIntrinsics, options?.transfer);
      const workerTrustedTypesRealm = createTrustedTypesRealm();
      Object.assign(scope, workerTrustedTypesRealm);
      Object.defineProperty(scope, "__tilefinchTrustedScriptForEval", {
        configurable: false, enumerable: false, writable: false,
        value: workerTrustedTypesRealm.__tilefinchTrustedScriptForEval,
      });
      scope.queueMicrotask = callback => {
        if (typeof callback !== "function")
          throw new TypeError("microtask callback must be callable");
        queueMicrotask(() => {
          /* close() discards later tasks, not the current task's microtask
             checkpoint. Keep queueMicrotask aligned with Promise reactions;
             terminate() still makes state inactive and suppresses both the
             callback's observable Worker work and any later task. */
          if (state.active) callback();
        });
      };
      const workerLanguages = Object.freeze(
          Array.from(ownerNavigator.languages || []).slice(0, 8),
        );
      workerNavigator = Object.create(WorkerNavigator.prototype);
      workerLocation = Object.create(WorkerLocation.prototype);
      const workerPromiseFacade = (
          target, methodNames, facadePrototype, transformResult,
        ) => {
          if (!target) return undefined;
          const facadeTarget = Object.create(
              facadePrototype || Object.getPrototypeOf(target),
            ),
            wrappers = Object.create(null);
          let facade = null;
          facade = new Proxy(facadeTarget, {
            get(object, key, receiver) {
              if (!methodNames.includes(key))
                return Reflect.get(object, key, receiver);
              if (!wrappers[key]) {
                const method = Reflect.get(target, key, target);
                wrappers[key] = function (...args) {
                  const WorkerPromise = state.realm?.Promise;
                  if (typeof WorkerPromise !== "function")
                    throw new DOMException(
                      "Worker is terminated", "InvalidStateError");
                  if (this !== facade)
                    return WorkerPromise.reject(
                      new TypeError("Illegal invocation"));
                  try {
                    const result = WorkerPromise.resolve(
                      Reflect.apply(method, target, args),
                    );
                    return typeof transformResult === "function"
                      ? result.then(value => transformResult(value, key))
                      : result;
                  } catch (error) {
                    return WorkerPromise.reject(error);
                  }
                };
                markNative(wrappers[key]);
              }
              return wrappers[key];
            },
          });
          return facade;
        },
        workerNavigatorValues = {
          userAgent: () => String(ownerNavigator.userAgent || ""),
          appCodeName: () => "Mozilla",
          appName: () => "Netscape",
          appVersion: () => {
            const userAgent = String(ownerNavigator.userAgent || "");
            return userAgent.startsWith("Mozilla/")
              ? userAgent.slice(8) : "";
          },
          language: () => String(ownerNavigator.language || ""),
          languages: () => workerLanguages,
          platform: () => String(ownerNavigator.platform || ""),
          product: () => "Gecko",
          productSub: () => String(ownerNavigator.productSub || ""),
          vendor: () => String(ownerNavigator.vendor || ""),
          vendorSub: () => String(ownerNavigator.vendorSub || ""),
          onLine: () => !!ownerNavigator.onLine,
          hardwareConcurrency: () =>
            Math.max(1, Number(ownerNavigator.hardwareConcurrency) || 1),
          deviceMemory: () => Number(ownerNavigator.deviceMemory) || 0.25,
          userAgentData: () => {
            const ownerUAData = ownerNavigator.userAgentData;
            if (!ownerUAData) return undefined;
            if (workerUAData === null) {
              workerUAData = workerPromiseFacade(
                ownerUAData, ["getHighEntropyValues"]);
              const workerUADataGet = (receiver, value) => {
                  if (receiver !== workerUAData)
                    throw new TypeError("Illegal invocation");
                  return value;
                },
                workerUADataToJSON = function toJSON() {
                  if (this !== workerUAData)
                    throw new TypeError("Illegal invocation");
                  return {
                    brands: ownerUAData.brands,
                    mobile: ownerUAData.mobile,
                    platform: ownerUAData.platform,
                  };
                };
              Object.defineProperties(workerUAData, {
                brands: {
                  configurable: true, enumerable: true,
                  get() {
                    return workerUADataGet(this, ownerUAData.brands);
                  },
                },
                mobile: {
                  configurable: true, enumerable: true,
                  get() {
                    return workerUADataGet(this, ownerUAData.mobile);
                  },
                },
                platform: {
                  configurable: true, enumerable: true,
                  get() {
                    return workerUADataGet(this, ownerUAData.platform);
                  },
                },
                toJSON: {
                  configurable: true, enumerable: true, writable: true,
                  value: workerUADataToJSON,
                },
              });
              markNative(workerUADataToJSON);
            }
            return workerUAData;
          },
          connection: () => ownerNavigator.connection,
          permissions: () => {
            if (workerPermissions === null) {
              const LocalPermissions = state.realm?.Permissions,
                LocalPermissionStatus = state.realm?.PermissionStatus,
                localizeStatus = value => {
                  if (!LocalPermissionStatus || value == null) return value;
                  const status = Object.create(LocalPermissionStatus.prototype);
                  let onchange = null;
                  return new Proxy(status, {
                    get(object, key, receiver) {
                      if (key === "name") return String(value.name || "");
                      if (key === "state") return String(value.state || "denied");
                      if (key === "onchange") return onchange;
                      return Reflect.get(object, key, receiver);
                    },
                    set(object, key, next, receiver) {
                      if (key === "onchange") {
                        onchange = typeof next === "function" ? next : null;
                        return true;
                      }
                      return Reflect.set(object, key, next, receiver);
                    },
                  });
                };
              workerPermissions = workerPromiseFacade(
                ownerNavigator.permissions, ["query"],
                LocalPermissions?.prototype, localizeStatus,
              );
            }
            return workerPermissions;
          },
          storage: () => {
            if (workerStorage === null) {
              const LocalStorageManager = state.realm?.StorageManager,
                WorkerPromise = state.realm?.Promise,
                ownerIntrinsics = workerCloneIntrinsics.owner,
                ownerPromise = ownerIntrinsics.Promise,
                localPromise = (operation, transform = value => value) => {
                  try {
                    return WorkerPromise.resolve(operation()).then(transform);
                  } catch (error) {
                    return WorkerPromise.reject(error);
                  }
                },
                workerAbortError = () => new DOMException(
                  "Worker is terminated", "AbortError"),
                guardExclusiveOwner = owner => {
                  if (state.active && !state.closing) return owner;
                  try { owner?._abort(workerAbortError()); } catch (_) {}
                  throw workerAbortError();
                },
                exclusivePromise = (operation, transform) => {
                  try {
                    const pending = ownerPromise.resolve(operation()),
                      guarded = Reflect.apply(ownerPromise.prototype.then,
                        pending, [guardExclusiveOwner]);
                    return WorkerPromise.resolve(guarded).then(transform);
                  } catch (error) {
                    return WorkerPromise.reject(error);
                  }
                },
                ensureOpfsMaps = () => {
                  if (workerOpfsOwners === null) {
                    workerOpfsOwners = createPrivateWeakMap();
                    workerOpfsFacades = createPrivateWeakMap();
                  }
                },
                ensureOpfsPrototypes = () => {
                  if (workerOpfsPrototypesReady) return;
                  const Base = state.realm?.FileSystemHandle,
                    FileType = state.realm?.FileSystemFileHandle,
                    DirectoryType = state.realm?.FileSystemDirectoryHandle,
                    WriterType = state.realm?.FileSystemWritableFileStream,
                    SyncType = state.realm?.FileSystemSyncAccessHandle,
                    WritableType = state.realm?.WritableStream;
                  if (!Base?.prototype || !FileType?.prototype
                      || !DirectoryType?.prototype || !WriterType?.prototype
                      || !SyncType?.prototype || !WritableType?.prototype)
                    return;
                  Object.setPrototypeOf(FileType.prototype, Base.prototype);
                  Object.setPrototypeOf(DirectoryType.prototype, Base.prototype);
                  Object.setPrototypeOf(
                    WriterType.prototype, WritableType.prototype);
                  const ownerForMethod = value => {
                    ensureOpfsMaps();
                    const owner = workerOpfsOwners.get(value);
                    if (!owner) throw new TypeError("Illegal invocation");
                    return owner;
                  },
                    defineMethod = (prototype, name, value) =>
                      Object.defineProperty(prototype, name, {
                        configurable: true, enumerable: true,
                        writable: true, value,
                      });
                  Object.defineProperties(Base.prototype, {
                    kind: { configurable: true, enumerable: true,
                      get() { return ownerForMethod(this).kind; } },
                    name: { configurable: true, enumerable: true,
                      get() { return ownerForMethod(this).name; } },
                  });
                  defineMethod(Base.prototype, "isSameEntry", function(other) {
                    return localPromise(() => ownerForMethod(this).isSameEntry(
                      ownerFor(other)));
                  });
                  defineMethod(Base.prototype, "queryPermission", function(...args) {
                    return localPromise(() => Reflect.apply(
                      ownerForMethod(this).queryPermission,
                      ownerForMethod(this), args));
                  });
                  defineMethod(Base.prototype, "requestPermission", function(...args) {
                    return localPromise(() => Reflect.apply(
                      ownerForMethod(this).requestPermission,
                      ownerForMethod(this), args));
                  });
                  defineMethod(FileType.prototype, "getFile", function() {
                    return localPromise(
                      () => ownerForMethod(this).getFile(), localizeFile);
                  });
                  defineMethod(FileType.prototype, "createWritable", function(options) {
                    return exclusivePromise(
                      () => ownerForMethod(this).createWritable(options),
                      localizeWriter);
                  });
                  defineMethod(FileType.prototype, "createSyncAccessHandle", function() {
                    return exclusivePromise(
                      () => ownerForMethod(this).createSyncAccessHandle(),
                      localizeSyncAccessHandle);
                  });
                  defineMethod(DirectoryType.prototype, "getFileHandle",
                    function(...args) { return localPromise(
                      () => Reflect.apply(ownerForMethod(this).getFileHandle,
                        ownerForMethod(this), args), localizeHandle); });
                  defineMethod(DirectoryType.prototype, "getDirectoryHandle",
                    function(...args) { return localPromise(
                      () => Reflect.apply(ownerForMethod(this).getDirectoryHandle,
                        ownerForMethod(this), args), localizeHandle); });
                  defineMethod(DirectoryType.prototype, "removeEntry",
                    function(...args) { return localPromise(() => Reflect.apply(
                      ownerForMethod(this).removeEntry,
                      ownerForMethod(this), args)); });
                  defineMethod(DirectoryType.prototype, "resolve",
                    function(candidate) { return localPromise(
                      () => ownerForMethod(this).resolve(ownerFor(candidate)),
                      value => value === null ? null : localArray(value)); });
                  for (const name of ["entries", "keys", "values"])
                    defineMethod(DirectoryType.prototype, name, function() {
                      return localizeIterator(
                        ownerForMethod(this)[name](), name === "entries");
                    });
                  defineMethod(DirectoryType.prototype, Symbol.asyncIterator,
                    function() { return localizeIterator(
                      ownerForMethod(this).entries(), true); });
                  for (const name of ["write", "seek", "truncate"])
                    defineMethod(WriterType.prototype, name, function(value) {
                      const direct = Reflect.get(this, name);
                      if (direct === WriterType.prototype[name])
                        throw new TypeError("Illegal invocation");
                      return Reflect.apply(direct, this, [value]);
                    });
                  defineMethod(SyncType.prototype, "read", function(buffer, options) {
                    const bytes = ownerMutableBytes(buffer),
                      owner = ownerForMethod(this);
                    return owner.read(bytes, syncAccessOptions(options));
                  });
                  defineMethod(SyncType.prototype, "write", function(buffer, options) {
                    const bytes = ownerMutableBytes(buffer);
                    return ownerForMethod(this).write(
                      bytes, syncAccessOptions(options));
                  });
                  for (const name of ["truncate", "getSize", "flush"])
                    defineMethod(SyncType.prototype, name, function(...args) {
                      return Reflect.apply(ownerForMethod(this)[name],
                        ownerForMethod(this), args);
                    });
                  defineMethod(SyncType.prototype, "close", function() {
                    const owner = ownerForMethod(this);
                    try { return owner.close(); }
                    finally { state.opfsWriters.delete(owner); }
                  });
                  workerOpfsPrototypesReady = true;
                },
                ownerFor = value => {
                  ensureOpfsMaps();
                  return workerOpfsOwners.get(value) || value;
                },
                localArray = value => {
                  const LocalArray = state.realm?.Array;
                  return typeof LocalArray?.from === "function"
                    ? LocalArray.from(value) : Array.from(value);
                },
                localMutableBytes = value => {
                  const LocalArrayBuffer = state.realm?.ArrayBuffer,
                    LocalUint8Array = state.realm?.Uint8Array;
                  if (typeof LocalArrayBuffer !== "function"
                      || typeof LocalUint8Array !== "function")
                    throw new TypeError("ArrayBuffer support is unavailable");
                  if (value instanceof LocalArrayBuffer)
                    return new LocalUint8Array(value);
                  if (LocalArrayBuffer.isView(value)) return new LocalUint8Array(
                    value.buffer, value.byteOffset, value.byteLength);
                  throw new TypeError("Expected an ArrayBuffer or view");
                },
                ownerMutableBytes = value => {
                  /* Both realms share one runtime. These synchronous methods
                     consume/copy the bytes before returning and retain no
                     caller buffer, so only the view needs an owner prototype.
                     Structured cloning here copies unrelated backing bytes
                     and pays generic message serialization on every write. */
                  const view = localMutableBytes(value);
                  return new ownerIntrinsics.Uint8Array(
                    view.buffer, view.byteOffset, view.byteLength);
                },
                syncAccessOptions = options => {
                  if (options == null) return undefined;
                  const at = options.at;
                  return at === undefined ? undefined : { at };
                },
                localizeFile = value => value == null ? value
                  : cloneWorkerValue(value, state.cloneIntrinsics),
                localizeIterator = (iterator, pair) => {
                  const local = {
                    next() {
                      return localPromise(() => iterator.next(), result => {
                        if (result?.done) return {
                          value: undefined, done: true,
                        };
                        let value = result?.value;
                        if (pair && Array.isArray(value)) value = localArray([
                          String(value[0]), localizeHandle(value[1]),
                        ]);
                        else if (value && typeof value === "object"
                                 && (value.kind === "file"
                                     || value.kind === "directory"))
                          value = localizeHandle(value);
                        return { value, done: false };
                      });
                    },
                    [Symbol.asyncIterator]() { return this; },
                  };
                  return local;
                },
                localizeWriter = owner => {
                  guardExclusiveOwner(owner);
                  ensureOpfsMaps();
                  ensureOpfsPrototypes();
                  const existing = workerOpfsFacades.get(owner);
                  if (existing) return existing;
                  const LocalWriter = state.realm?.FileSystemWritableFileStream,
                    LocalWritableStream = state.realm?.WritableStream,
                    methods = new Map();
                  if (typeof LocalWritableStream !== "function") return owner;
                  const localWrite = LocalWritableStream.prototype._write;
                  const target = new LocalWritableStream({
                    write(value) {
                      return localPromise(() => owner.write(value));
                    },
                    close() {
                      return localPromise(() => owner.close()).then(
                        value => {
                          state.opfsWriters.delete(owner);
                          return value;
                        },
                        error => {
                          state.opfsWriters.delete(owner);
                          throw error;
                        });
                    },
                    abort(reason) {
                      return localPromise(() => owner.abort(
                        cloneWorkerValue(reason, ownerIntrinsics))).then(
                        value => {
                          state.opfsWriters.delete(owner);
                          return value;
                        },
                        error => {
                          state.opfsWriters.delete(owner);
                          throw error;
                        });
                    },
                  });
                  Object.defineProperty(target, "_write", { value(value) {
                    /* Snapshot before the local stream queues the operation,
                       not later when it forwards the write to the owner. */
                    try {
                      const copy = cloneWorkerValue(value, ownerIntrinsics);
                      return Reflect.apply(localWrite, this, [copy, owner._charge(copy)]);
                    } catch (error) {
                      return WorkerPromise.reject(error);
                    }
                  }});
                  if (LocalWriter?.prototype)
                    Object.setPrototypeOf(target, LocalWriter.prototype);
                  const facade = new Proxy(target, {
                    get(object, key, receiver) {
                      if (["write", "seek", "truncate"].includes(key)) {
                        if (!methods.has(key)) methods.set(key, value => {
                          if (object.locked)
                            return WorkerPromise.reject(
                              new TypeError("stream is locked"));
                          const command = key === "write" ? value
                            : key === "seek"
                              ? { type: "seek", position: value }
                              : { type: "truncate", size: value };
                          return object._write(command);
                        });
                        return methods.get(key);
                      }
                      return Reflect.get(object, key, receiver);
                    },
                  });
                  workerOpfsOwners.set(facade, owner);
                  workerOpfsFacades.set(owner, facade);
                  state.opfsWriters.add(owner);
                  return facade;
                },
                localizeSyncAccessHandle = owner => {
                  guardExclusiveOwner(owner);
                  ensureOpfsMaps();
                  ensureOpfsPrototypes();
                  const existing = workerOpfsFacades.get(owner);
                  if (existing) return existing;
                  const LocalSync = state.realm?.FileSystemSyncAccessHandle,
                    facade = Object.create(LocalSync?.prototype || null);
                  workerOpfsOwners.set(facade, owner);
                  workerOpfsFacades.set(owner, facade);
                  state.opfsWriters.add(owner);
                  return facade;
                },
                localizeHandle = owner => {
                  if (!owner || (owner.kind !== "file"
                                 && owner.kind !== "directory")) return owner;
                  ensureOpfsMaps();
                  ensureOpfsPrototypes();
                  const existing = workerOpfsFacades.get(owner);
                  if (existing) return existing;
                  const LocalBase = state.realm?.FileSystemHandle,
                    LocalType = owner.kind === "file"
                    ? state.realm?.FileSystemFileHandle
                    : state.realm?.FileSystemDirectoryHandle,
                    target = Object.create(LocalType?.prototype || null),
                    methods = new Map();
                  if (LocalBase?.prototype && LocalType?.prototype
                      && Object.getPrototypeOf(LocalType.prototype)
                           !== LocalBase.prototype)
                    Object.setPrototypeOf(
                      LocalType.prototype, LocalBase.prototype);
                  let facade;
                  facade = new Proxy(target, {
                    get(object, key, receiver) {
                      if (key === "kind" || key === "name") return owner[key];
                      if (key === "getFile" && owner.kind === "file")
                        return methods.get(key) || (methods.set(key, () =>
                          localPromise(() => owner.getFile(), localizeFile)),
                        methods.get(key));
                      if (key === "createWritable" && owner.kind === "file")
                        return methods.get(key) || (methods.set(key, options =>
                          exclusivePromise(() => owner.createWritable(options),
                                           localizeWriter)), methods.get(key));
                      if (key === "createSyncAccessHandle"
                          && owner.kind === "file")
                        return methods.get(key) || (methods.set(key, () =>
                          exclusivePromise(() => owner.createSyncAccessHandle(),
                                           localizeSyncAccessHandle)),
                          methods.get(key));
                      if ((key === "getFileHandle" || key === "getDirectoryHandle")
                          && owner.kind === "directory")
                        return methods.get(key) || (methods.set(key, (...args) =>
                          localPromise(() => Reflect.apply(owner[key], owner, args),
                                       localizeHandle)), methods.get(key));
                      if (key === "removeEntry" && owner.kind === "directory")
                        return methods.get(key) || (methods.set(key, (...args) =>
                          localPromise(() => Reflect.apply(owner[key], owner, args))),
                        methods.get(key));
                      if (key === "resolve" && owner.kind === "directory")
                        return methods.get(key) || (methods.set(key, candidate =>
                          localPromise(() => owner.resolve(ownerFor(candidate)),
                            value => value === null ? null : localArray(value))),
                        methods.get(key));
                      if ((key === "entries" || key === "keys" || key === "values")
                          && owner.kind === "directory")
                        return methods.get(key) || (methods.set(key, () =>
                          localizeIterator(owner[key](), key === "entries")),
                        methods.get(key));
                      if (key === Symbol.asyncIterator && owner.kind === "directory")
                        return () => localizeIterator(owner.entries(), true);
                      if (key === "isSameEntry")
                        return methods.get(key) || (methods.set(key, candidate =>
                          localPromise(() => owner.isSameEntry(ownerFor(candidate)))),
                        methods.get(key));
                      if (key === "queryPermission" || key === "requestPermission")
                        return methods.get(key) || (methods.set(key, (...args) =>
                          localPromise(() => Reflect.apply(owner[key], owner, args))),
                        methods.get(key));
                      return Reflect.get(object, key, receiver);
                    },
                  });
                  workerOpfsOwners.set(facade, owner);
                  workerOpfsFacades.set(owner, facade);
                  return facade;
                },
                localizeStorageResult = (value, method) => {
                  if (method === "getDirectory") return localizeHandle(value);
                  if (method !== "estimate" || value == null) return value;
                  const result = Object.create(
                    state.realm?.Object?.prototype || Object.prototype,
                  );
                  result.usage = Math.max(0, Number(value.usage) || 0);
                  result.quota = Math.max(0, Number(value.quota) || 0);
                  return result;
                };
              const storageMethods = ["estimate", "persisted"];
              if (typeof ownerNavigator.storage?.getDirectory === "function")
                storageMethods.push("getDirectory");
              workerStorage = workerPromiseFacade(
                ownerNavigator.storage, storageMethods,
                LocalStorageManager?.prototype, localizeStorageResult,
              );
            }
            return workerStorage;
          },
          gpu: () => {
            return workerGPU || undefined;
          },
        },
        workerLocationValues = {
          href: () => workerLocationURL.href,
          origin: () => workerOrigin,
          protocol: () => workerLocationURL.protocol,
          host: () => workerLocationURL.host,
          hostname: () => workerLocationURL.hostname,
          port: () => workerLocationURL.port,
          pathname: () => workerLocationURL.pathname,
          search: () => workerLocationURL.search,
          hash: () => workerLocationURL.hash,
        };
      for (const name of Object.keys(workerNavigatorValues)) {
        const read = workerNavigatorValues[name];
        Object.defineProperty(WorkerNavigator.prototype, name, {
          configurable: true,
          enumerable: true,
          get() {
            if (this !== workerNavigator) throw new TypeError("Illegal invocation");
            return read();
          },
        });
      }
      for (const name of Object.keys(workerLocationValues)) {
        const read = workerLocationValues[name];
        Object.defineProperty(WorkerLocation.prototype, name, {
          configurable: true,
          enumerable: true,
          get() {
            if (this !== workerLocation) throw new TypeError("Illegal invocation");
            return read();
          },
        });
      }
      Object.defineProperty(WorkerLocation.prototype, "toString", {
        configurable: true,
        enumerable: true,
        writable: true,
        value() {
          if (this !== workerLocation) throw new TypeError("Illegal invocation");
          return workerLocationURL.href;
        },
      });
      Object.defineProperties(WorkerGlobalScope.prototype, {
        navigator: {
          configurable: true,
          enumerable: true,
          get() {
            if (this !== state.scope && this !== scope)
              throw new TypeError("Illegal invocation");
            return workerNavigator;
          },
        },
        location: {
          configurable: true,
          enumerable: true,
          get() {
            if (this !== state.scope && this !== scope)
              throw new TypeError("Illegal invocation");
            return workerLocation;
          },
        },
      });
      for (const prototype of [
        WorkerNavigator.prototype,
        WorkerLocation.prototype,
        WorkerGlobalScope.prototype,
      ]) {
        for (const name of Reflect.ownKeys(prototype)) {
          const descriptor = Object.getOwnPropertyDescriptor(prototype, name);
          markNative(descriptor?.value);
          markNative(descriptor?.get);
          markNative(descriptor?.set);
        }
      }
      /* Browser-owned platform objects are stable but extensible. Libraries
         may attach realm-local bookkeeping to navigator and location; only
         immutable value snapshots such as languages should be frozen. */
      /* The worker runs in its own realm (see createWorkerRealmNative).
         Only explicitly supported Web Platform names resolve, read-only, to
         the owner's implementations through this fallback deep in the
         prototype chain.  This keeps lazy constructor groups available while
         preventing owner-defined page state from entering the worker realm.
         An eagerly defined shared name resolves to the value hardening.js
         captured before the owner's script ran, so an owner that replaced
         XMLHttpRequest, WebSocket or Event, say, does not hand its own
         constructor to the worker. So do EventSource, FileReader, GPU and
         WGSLLanguageFeatures: their lazy modules record their constructors
         in that table as they load. Known gap: another lazily defined name
         (streams, IndexedDB, WebAssembly, Intl, ...) resolves to whatever
         the owner page has left at that global when the worker reads it;
         capturing those would need every lazy group's constructors
         recorded as it loads. The owner page and its workers are one
         origin, and the shared prototypes carry the owner's patches either
         way. */
      const fallback = new Proxy(Object.create(EventTarget.prototype), {
        has(target, key) {
          const present = key in target ||
            (typeof key === "string" && workerSharedGlobalNames.has(key) &&
              (key in eventInterfaces || key in globalThis));
          if (!present) traceMissingWorkerCapability("has", key);
          return present;
        },
        get(target, key, receiver) {
          if (key in target) return Reflect.get(target, key, receiver);
          if (typeof key === "string" && workerSharedGlobalNames.has(key))
            return key in eventInterfaces ? eventInterfaces[key]
              : globalThis[key];
          traceMissingWorkerCapability("get", key);
          return undefined;
        },
        set(target, key, value, receiver) {
          return Reflect.defineProperty(receiver, key, {
            value,
            writable: true,
            enumerable: true,
            configurable: true,
          });
        },
      });
      Object.setPrototypeOf(WorkerGlobalScope.prototype, fallback);
      /* DedicatedWorkerGlobalScope.close(): messages the worker already
         posted in this task still reach the owner, further tasks queued to
         the worker (timers, owner messages) are discarded, and shutdown runs
         as its own platform task after the current worker task. */
      scope.close = () => {
        if (!state.active || state.closing) return;
        state.closing = true;
        /* Shut down once the closing task has ended and every message
           the worker posted (before or after close()) has reached the
           owner. Timer order alone cannot express that: a zero-delay
           timer scheduled during a drain may run in the same pass. */
        const closeTimer = scheduleTask(() => {
          state.closeTaskEnded = true;
          finishWorkerClose(state);
        });
        /* A full owner timer queue must not strand a closing Worker.  A
           microtask runs after the current Worker evaluation, avoiding realm
           destruction while its stack is still active. */
        if (!closeTimer)
          queueMicrotask(() => {
            state.closeTaskEnded = true;
            finishWorkerClose(state);
          });
      };
      scope.__tilefinchImportScripts = (...urls) => {
        if (!state.active)
          throw new DOMException("Worker is terminated", "InvalidStateError");
        if (workerType === "module")
          throw new TypeError("importScripts is unavailable in a module Worker");
        for (const value of urls) {
          /* Absolute URLs ignore the worker's base, so a blob: Worker can
             import network scripts; a relative one against blob: fails. */
          const importedReference = trustedString(value);
          let importedURL;
          try {
            importedURL = new URL(importedReference, workerURL).href;
          } catch (_) {
            throw new DOMException("Invalid script URL", "SyntaxError");
          }
          const importedBlob = blobForURL(importedURL);
          if (!importedBlob && !/^https?:/.test(importedURL))
            throw new DOMException(
              "Worker script could not be loaded", "NetworkError");
          const importedSource = importedBlob
            ? workerSourceForBlob(importedBlob)
            : fetchWorkerScriptSync(importedURL, "cors", "same-origin");
          runWorkerNative(state.realm, importedSource, importedURL, 2);
        }
      };
      scope.__tilefinchWorkerType = workerType;
      scope.__tilefinchWorkerBlobBytes = globalThis.__tilefinchBlobBytes;
      scope.__tilefinchWorkerBlobText = blobTextForWorker;
      scope.__tilefinchOwnerWorkerPrototype = globalThis.Worker.prototype;
      scope.__tilefinchCreateNestedWorker = (url, options) => {
        const nestedURL = new URL(trustedString(url), workerURL).href,
          child = new globalThis.Worker(nestedURL, options),
          childState = workerStates.get(child);
        state.children.add(child);
        if (childState) {
          childState.parentChildren = state.children;
          childState.selfWorker = child;
        }
        return child;
      };
      const trackWeak = (set, value) => {
        if (set.size >= 32) {
          for (const entry of set) if (!entry.deref()) set.delete(entry);
        }
        const ref = typeof WeakRef === "function"
          ? new WeakRef(value)
          : { deref: () => value };
        set.add(ref);
        return ref;
      };
      /* These two construction hooks exist only while the fresh realm builds
         its Worker-local XHR facade. The facade closes over their values and
         they are removed from the inherited scope before author code runs. */
      scope.__tilefinchRegisterWorkerXHR = (newTarget) => {
        const xhr = createWorkerXHR(newTarget),
          ref = trackWeak(state.xhrs, xhr);
        addListener(xhr, "loadend", () => state.xhrs.delete(ref));
        return xhr;
      };
      scope.__tilefinchRegisterWorkerFileReader = (reader) => {
        const ref = trackWeak(state.fileReaders, reader);
        addListener(reader, "loadend", () => state.fileReaders.delete(ref));
      };
      scope.__tilefinchRegisterWorkerWebSocket = (socket) => {
        state.webSockets.add(socket);
        addListener(socket, "close", () => state.webSockets.delete(socket));
      };
      /* A factory of its own, so the values and keys its connections
         read are built with the worker's constructors (indexeddb.js),
         made through the share, never through a name the page can
         replace. Reading indexedDB loads the module; a page that replaced
         it before then gives its own. */
      scope.__tilefinchGetOwnerIndexedDB = () => {
        const own = () => share.workerIndexedDB?.(state.cloneIntrinsics);
        let factory = own();
        if (!factory) {
          const owner = globalThis.indexedDB;
          factory = own() || owner;
        }
        return factory;
      };
      scope.__tilefinchOwnerGPU = ownerNavigator.gpu;
      scope.__tilefinchGPUBridge = workerIntrinsics;
      scope.__tilefinchRegisterWorkerIDBRequest = (request, tracksDatabase) => {
        if (!tracksDatabase || !request ||
            typeof request.addEventListener !== "function") return;
        addListener(request, "success", () => {
          let database = null;
          try { database = request.result; } catch (_) {}
          if (!database) return;
          if (state.active) {
            const ref = trackWeak(state.idbConnections, database);
            addListener(database, "close", () => state.idbConnections.delete(ref));
          } else {
            try { abortIndexedDBForWorker(database); } catch (_) {}
          }
        }, { once: true });
      };
      scope.__tilefinchWorkerScriptURL = workerURL;
      scope.__tilefinchWorkerEventInterfaces = eventInterfaces;
      scope.__tilefinchWorkerFontShorthand = fontShorthandValid;
      state.realm = createWorkerRealmNative(
        scope, DedicatedWorkerGlobalScope.prototype,
        workerRealmConstructorInit);
      workerGPU = state.realm?.__tilefinchWorkerGPUFacade || undefined;
      if (state.realm) delete state.realm.__tilefinchWorkerGPUFacade;
      delete scope.__tilefinchRegisterWorkerXHR;
      delete scope.__tilefinchRegisterWorkerFileReader;
      delete scope.__tilefinchRegisterWorkerWebSocket;
      delete scope.__tilefinchGetOwnerIndexedDB;
      delete scope.__tilefinchOwnerGPU;
      delete scope.__tilefinchGPUBridge;
      delete scope.__tilefinchRegisterWorkerIDBRequest;
      delete scope.__tilefinchWorkerScriptURL;
      delete scope.__tilefinchWorkerFontShorthand;
      delete scope.__tilefinchImportScripts;
      delete scope.__tilefinchWorkerType;
      delete scope.__tilefinchScheduleWorkerTask;
      delete scope.__tilefinchCancelWorkerTask;
      delete scope.__tilefinchWorkerBlobBytes;
      delete scope.__tilefinchWorkerBlobText;
      delete scope.__tilefinchOwnerWorkerPrototype;
      delete scope.__tilefinchCreateNestedWorker;
      state.cloneIntrinsics = workerCloneIntrinsics.capture(state.realm);
      /* A fresh QuickJS global stringifies as [object global]; the worker
         global must present as its scope interface. */
      Object.defineProperty(state.realm, Symbol.toStringTag, {
        value: "DedicatedWorkerGlobalScope",
        configurable: true,
      });
      state.scope = state.realm;
        const retainedSource = blob ? workerSourceForBlob(blob) : null,
          evaluateWorkerSource = (source) => {
            if (!state.active) return;
            setCryptoBufferNormalizer(
              scope.crypto,
              runWorkerNative(
                state.realm,
                "value=>value instanceof ArrayBuffer?"
                  + "new Uint8Array(value):value",
                workerURL, 3,
              ),
              runWorkerNative(
                state.realm,
                "value=>new Uint8Array(value).slice().buffer",
                workerURL, 3,
              ),
            );
            const result = runWorkerNative(
              state.realm, source, workerURL,
              workerType === "module" ? 1 : 0,
              workerType === "module" ? workerCredentials : "same-origin");
            // The listener can already be installed ahead of top-level
            // await (and may supply what the module is awaiting).
            const inbox = state.startupInbound;
            state.startupInbound = null;
            if (state.active && inbox) {
              // Cancel still-queued reservations before draining so already
              // parked entries do not fall behind younger reservations.
              for (const entry of inbox) if (entry.task) cancelTimer(entry.task);
              for (const entry of inbox) {
                if (scheduleTask(entry.deliver)) continue;
                workerProgress.inboundDropped++;
                reportWorkerError(this, new DOMException(
                  "Worker message task quota exceeded", "QuotaExceededError"), workerURL);
              }
            }
            /* The completion of an ES module, including top-level await,
               is its evaluation promise, not a successful compile. */
            return workerType === "module" ? result : undefined;
          },
          workerStarted = () => {
            if (!state.active) return;
            workerProgress.startCompletions++;
            workerProgress.lastId = state.id;
            workerProgress.lastTaskMs = workerProgressClock.now();
          },
          failWorkerStart = (error, terminateAfter = false) => {
            if (!state.active) return;
            workerProgress.startFailures++;
            if (state.startupInbound) {
              workerProgress.inboundDropped += state.startupInbound.length;
              for (const entry of state.startupInbound)
                if (entry.task) cancelTimer(entry.task);
              state.startupInbound = null;
            }
            // Keep replies already queued by a worker-global error handler.
            reportWorkerError(this, error, workerURL);
            if (terminateAfter) shutdownWorkerState(state, 3);
          };
        /* Snapshot a retained Blob before revokeObjectURL can remove its URL.
           Network Workers instead use the ordinary bounded fetch scheduler,
           with worker-src/mixed-content/CORS policy applied at its native
           destination, and are tied to terminate()/close() through the
           Worker's lifetime signal. */
        state.startTimer = scheduleTask(() => {
          state.startTimer = 0;
          if (!state.active) return;
          if (traceWorkerLifecycle)
            traceWorkerNative("worker-lifecycle", {
              stage: "start-fire", id: state.id,
              at: workerProgressClock.now(),
            });
          try {
            if (retainedSource !== null) {
              promiseThen(Promise.resolve(evaluateWorkerSource(retainedSource)),
                workerStarted, failWorkerStart);
              return;
            }
            let scriptLoaded = false;
            const workerFetchURL = workerURL.includes("#")
              ? workerURL.slice(0, workerURL.indexOf("#")) : workerURL;
            const evaluatedScript = fetchWorkerScript(workerFetchURL, {
              mode: workerType === "module" ? "cors" : "same-origin",
              credentials: workerType === "module"
                ? workerCredentials : "same-origin",
              signal: controllerSignal(state.abortController),
            }).then(response => {
              if (!response || !response.ok)
                throw new DOMException(
                  "Worker script could not be loaded", "NetworkError");
              return response.text();
            }).then(source => {
              scriptLoaded = true;
              return evaluateWorkerSource(source);
            });
            promiseThen(evaluatedScript, workerStarted, (error) => {
              failWorkerStart(error, !scriptLoaded);
            });
          } catch (error) {
            failWorkerStart(error);
          }
        });
        if (!state.startTimer)
          throw new DOMException(
            "Worker startup task quota exceeded", "QuotaExceededError");
        if (traceWorkerLifecycle)
          traceWorkerNative("worker-lifecycle", {
            stage: "start-schedule", id: state.id,
            at: workerProgressClock.now(),
          });
      } catch (error) {
        activeWorkers--;
        workerProgress.startFailures++;
        if (state) state.active = false;
        if (state?.realm) {
          try {
            destroyWorkerRealmNative(state.realm);
          } catch (_) {}
          state.realm = null;
        }
        if (state) state.scope = null;
        /* The failed constructor never publishes its owner. Its private
           state and callback cycle are collected together. */
        throw error;
      }
    }
    get onmessage() {
      return workerStates.get(this)?.handlers.message.value || null;
    }
    set onmessage(value) {
      const state = workerStates.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      setEventHandler(this, state.handlers, "message", value);
    }
    get onerror() {
      return workerStates.get(this)?.handlers.error.value || null;
    }
    set onerror(value) {
      const state = workerStates.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      setEventHandler(this, state.handlers, "error", value);
    }
    get onmessageerror() {
      return workerStates.get(this)?.handlers.messageerror.value || null;
    }
    set onmessageerror(value) {
      const state = workerStates.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      setEventHandler(this, state.handlers, "messageerror", value);
    }
    postMessage(value) {
      const state = workerStates.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      requireMessage(arguments.length, "Worker");
      /* HTML silently discards messages posted after terminate(). The Worker
         object remains a valid EventTarget; termination is not an invocation
         or serialization error. */
      if (!state.active) return;
      if (arguments.length > 1) workerProgress.inboundTransferArguments++;
      traceWorkerMessage("owner-to-worker", value);
      /* Transfer-option getters can terminate the Worker. An admitted clone
         borrows its realm constructors until that call finishes, while later
         calls still see the retired state and do no serialization. */
      const ports = [], cloneIntrinsics = state.cloneIntrinsics;
      let copied;
      const deliver = () => {
        if (!state.active || state.closing) {
          workerProgress.inboundDropped++;
          return;
        }
        workerProgress.inboundDelivered++;
        workerProgress.lastId = state.id;
        workerProgress.lastTaskMs = workerProgressClock.now();
        const event = trustedEvent(createMessageEvent(
          "message", copied, "", null, ports));
        globalThis.__tilefinchPrepareEvent(
          event, state.scope, [state.scope]);
        let eventFinished = false;
        const finish = () => {
          if (eventFinished) return;
          eventFinished = true;
          globalThis.__tilefinchFinishEventDispatch(event);
          globalThis.__tilefinchRecordEvent();
        };
        try {
          if (!eventState(event).stopped)
            invokeEventTargetCheckpointed(
              state.scope, event, 2,
              state.scopeErrorObserver, null, finish);
          else finish();
        } catch (error) {
          finish();
          throw error;
        }
      };
      const inbox = state.startupInbound;
      let entry = null;
      if (inbox) {
        entry = { deliver, task: 0 };
        // Reserve the scheduler slot before detaching transferables, just
        // like ordinary delivery. Yielding during startup parks the entry.
        entry.task = scheduleTask(() => { entry.task = 0; });
        if (entry.task) inbox.push(entry);
      }
      const queued = inbox ? entry?.task : scheduleTask(deliver);
      if (!queued) {
        workerProgress.inboundDropped++;
        throw new DOMException(
          "Worker message task quota exceeded", "QuotaExceededError");
      }
      state.cloneDepth = (state.cloneDepth || 0) + 1;
      try {
        const transferOrOptions = arguments[1],
          transfer = transferOrOptions &&
              typeof transferOrOptions === "object" &&
              !Array.isArray(transferOrOptions) &&
              "transfer" in transferOrOptions
            ? transferOrOptions.transfer : transferOrOptions;
        copied = cloneWorkerValue(value, cloneIntrinsics, transfer, ports);
      } catch (error) {
        cancelTimer(queued);
        if (inbox) {
          const index = inbox.indexOf(entry);
          if (index >= 0) inbox.splice(index, 1);
        }
        throw error;
      } finally {
        state.cloneDepth--;
        if (!state.active) retireWorkerRealm(state);
      }
      workerProgress.inboundQueued++;
      workerProgress.lastId = state.id;
    }
    terminate() {
      const state = workerStates.get(this);
      if (!state) throw new TypeError("Illegal invocation");
      shutdownWorkerState(state, 1);
    }
  };
  /* Shared by Worker.terminate() and DedicatedWorkerGlobalScope.close().
     Besides timers and listeners, abort every fetch the worker started so
     its continuations stop consuming the page's callback and network
     budgets after termination. */
  function finishWorkerClose(state) {
    if (state.closing && state.closeTaskEnded && !(state.outboundPending > 0))
      shutdownWorkerState(state, 2);
  }
  function retireWorkerRealm(state) {
    /* A transfer getter may terminate during cloning. Stop delivery at once,
       but keep constructors callable until the admitted clone unwinds. */
    if (!state.realm || state.cloneDepth > 0) return;
    try { destroyWorkerRealmNative(state.realm); } catch (_) {}
    state.realm = null;
  }
  function shutdownWorkerState(state, reason = 0) {
    if (!state.active) return;
    if (traceWorkerLifecycle)
      try {
        traceWorkerNative("worker-lifecycle", {
          stage: "terminate", id: state.id, reason,
          at: workerProgressClock.now(),
        });
      } catch (_) {}
    state.active = false;
    if (state.startupInbound) {
      const inbound = state.startupInbound;
      state.startupInbound = null;
      workerProgress.inboundDropped += inbound.length;
      for (let i = 0; i < inbound.length; i++) {
        const entry = inbound[i];
        if (entry?.task) try { cancelTimer(entry.task); } catch (_) {}
      }
      inbound.length = 0;
    }
    if (state.performanceObservers) {
      try {
        trustedSetForEach(state.performanceObservers, (observer) => {
          const observerState = workerPerformanceObserverStates.get(observer);
          if (!observerState) return;
          trustedSetDelete(deferredWorkerPerformanceObservers, observerState);
          observerState.pending = false;
          observerState.records.length = 0;
        });
      } catch (_) {}
      try { trustedSetClear(state.performanceObservers); } catch (_) {}
    }
    activeWorkers--;
    workerProgress.terminations++;
    workerProgress.lastId = state.id;
    workerProgress.lastTerminationReason = reason;
    workerProgress.lastTaskMs = workerProgressClock.now();
    try {
      trustedSetForEach(state.opfsWriters, (writer) => {
        try { writer._abort(new DOMException(
          "Worker is terminated", "AbortError")); } catch (_) {}
      });
    } catch (_) {}
    try { trustedSetClear(state.opfsWriters); } catch (_) {}
    /* The stopped realm can no longer see its derivations settle. */
    try { stopCryptoScope(state.crypto, false); } catch (_) {}
    state.crypto = null;
    retireWorkerRealm(state);
    if (state.startTimer) {
      try { cancelTimer(state.startTimer); } catch (_) {}
      state.startTimer = 0;
    }
    const timerCount = trustedSetSize(state.timers);
    try {
      trustedSetForEach(state.timers, (id) => {
        try { cancelTimer(id); } catch (_) {}
      });
    } catch (_) {}
    workerProgress.pendingTimers = Math.max(
      0, workerProgress.pendingTimers - timerCount);
    try { trustedSetClear(state.timers); } catch (_) {}
    if (state.parentChildren)
      try { trustedSetDelete(state.parentChildren, state.selfWorker); }
      catch (_) {}
    state.parentChildren = null;
    state.selfWorker = null;
    try {
      trustedSetForEach(state.xhrs, (ref) => {
        const xhr = trustedWeakRefDeref(ref);
        if (xhr) try { abortXHRForWorker(xhr); } catch (_) {}
      });
    } catch (_) {}
    try { trustedSetClear(state.xhrs); } catch (_) {}
    try {
      trustedSetForEach(state.fileReaders, (ref) => {
        const reader = trustedWeakRefDeref(ref);
        if (reader) try { abortFileReaderForWorker(reader); } catch (_) {}
      });
    } catch (_) {}
    try { trustedSetClear(state.fileReaders); } catch (_) {}
    try {
      trustedSetForEach(state.webSockets, (socket) => {
        try { closeWebSocketForWorker(socket); } catch (_) {}
      });
    } catch (_) {}
    try { trustedSetClear(state.webSockets); } catch (_) {}
    try {
      trustedSetForEach(state.idbConnections, (ref) => {
        const database = trustedWeakRefDeref(ref);
        if (database) try { abortIndexedDBForWorker(database); } catch (_) {}
      });
    } catch (_) {}
    try { trustedSetClear(state.idbConnections); } catch (_) {}
    const children = [];
    try {
      trustedSetForEach(state.children, (child) => {
        children[children.length] = child;
      });
    } catch (_) {}
    try { trustedSetClear(state.children); } catch (_) {}
    for (let i = 0; i < children.length; i++) {
      try {
        const childState = workerStates.get(children[i]);
        if (childState) shutdownWorkerState(childState, reason);
        else children[i].terminate();
      } catch (_) {}
    }
    /* Termination stops Worker execution but does not stop the Worker object
       from being an EventTarget for synthetic author events. Keep its owner
       listener map until the object itself becomes unreachable. */
    if (state.abortController) {
      try {
        abortWith(state.abortController,
          new DOMException("Worker is terminated", "AbortError"));
      } catch (_) {}
      state.abortController = null;
    }
    state.scope = null;
    /* Keep the owner EventTarget, not the stopped realm's constructors and
       global handlers. The private table has only the fixed handler slots. */
    try { share.workerIndexedDB?.(state.cloneIntrinsics, true); } catch (_) {}
    state.cloneIntrinsics = null;
    const handlerKeys = workerIntrinsics.keys(state.scopeHandlers);
    for (let i = 0; i < handlerKeys.length; i++) {
      const slot = state.scopeHandlers[handlerKeys[i]];
      slot.value = null;
      slot.wrapper = null;
    }
  }
  defineProperty(globalThis.Worker.prototype, Symbol.toStringTag, {
    configurable: true,
    value: "Worker",
  });
  markNative(globalThis.Worker);
  for (const key of ownKeys(globalThis.Worker.prototype)) {
    const descriptor = getOwnPropertyDescriptor(
      globalThis.Worker.prototype,
      key,
    );
    markNative(descriptor?.value);
    markNative(descriptor?.get);
    markNative(descriptor?.set);
  }
});
