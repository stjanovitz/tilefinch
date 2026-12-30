/* Script-to-DOM bridge calls that pages make in bulk (Internet Archive's
   lit components: template walks, @queryAll reads, per-frame cell
   measurement). Each cheaper path is checked twice: against the semantics a
   page can observe (descriptors, identity, liveness, overrides, filter
   ordering), and by a count that shows the bridge does less work. */
#include "tilefinch_test_common.h"

typedef struct {
    Budget budget;
    NavigationSession session;
} BridgePage;

static bool bridge_page_open(BridgePage *page, const char *html)
{
    budget_init(&page->budget, 24u * MIB);
    if (!budget_install_lexbor(&page->budget)) return false;
    if (!navigation_init(&page->session, &page->budget, 2)) return false;
    navigation_enable_scripts(&page->session, 6u * MIB, 4000);
    uint64_t generation = navigation_begin(&page->session);
    return navigation_commit_html(&page->session, generation,
                                  "https://bridge-calls.test/", html,
                                  strlen(html), 480, NULL, NULL, true)
        && page->session.page.runtime != NULL;
}

static bool bridge_page_eval(BridgePage *page, const char *script,
                             const char *expected)
{
    ScriptResult *result = &page->session.page.script_result;
    if (!script_runtime_evaluate_diagnostic(page->session.page.runtime,
                                            script, "<bridge-calls>",
                                            result)) {
        fprintf(stderr, "bridge-calls: evaluation failed: %s %s\n",
                result->summary, result->error);
        return false;
    }
    if (strcmp(result->summary, expected) != 0) {
        fprintf(stderr, "bridge-calls: expected '%s', got '%s'\n", expected,
                result->summary);
        return false;
    }
    return true;
}

static bool bridge_page_close(BridgePage *page)
{
    navigation_destroy(&page->session);
    return page->budget.current == 0 && budget_uninstall_lexbor(&page->budget);
}

static const char bridge_page_html[] =
    "<!doctype html><html><body>"
    "<div id=list><span class=c id=a>a</span><span class=c id=b>b</span>"
    "<i><span class=c id=c>c</span></i></div>"
    "<div id=cells style='width:200px'>"
    "<div class=cell style='height:20px' data-cell-index=0 data-rendered></div>"
    "<div class=cell style='height:31px' data-cell-index=1></div>"
    "<div class=cell style='height:0px'></div>"
    "<div class=cell style='display:none;height:9px'></div>"
    "</div><x-host id=host></x-host></body></html>";

/* A static NodeList: an ordinary object of NodeList.prototype whose indices
   are enumerable, configurable, read-only own data properties and whose
   length is a configurable, read-only, non-enumerable own data property.
   Every receiver kind, the empty list, and a fresh object per call. */
static int test_query_all_list_semantics(void)
{
    puts("test: querySelectorAll returns the same static NodeList shape");
    BridgePage page;
    CHECK(bridge_page_open(&page, bridge_page_html));
    CHECK(bridge_page_eval(&page,
        "(()=>{const out=[];"
        "const shape=(l)=>{const names=Object.getOwnPropertyNames(l).join(',');"
        "const d=Object.getOwnPropertyDescriptors(l);let flags='';"
        "for(const k of Object.getOwnPropertyNames(l)){const x=d[k];"
        "flags+=k+':'+(x.writable?'w':'-')+(x.enumerable?'e':'-')"
        "+(x.configurable?'c':'-')+(typeof x.get)+';'}"
        "return names+'|'+flags+'|'+Object.keys(l).join(',')"
        "+'|'+Object.getOwnPropertySymbols(l).length"
        "+'|'+(Object.getPrototypeOf(l)===NodeList.prototype)"
        "+'|'+(l instanceof NodeList)+'|'+Array.isArray(l)"
        "+'|'+Object.prototype.toString.call(l)+'|'+Object.isExtensible(l)"
        "+'|'+Object.isFrozen(l)};"
        "const list=document.getElementById('list');"
        "const host=document.getElementById('host');"
        "const root=host.attachShadow({mode:'open'});"
        "root.innerHTML='<b class=c>x</b><b class=c>y</b>';"
        "const frag=document.createDocumentFragment();"
        "frag.appendChild(document.createElement('span')).className='c';"
        "out.push(shape(document.querySelectorAll('.c')));"
        "out.push(shape(list.querySelectorAll('.c')));"
        "out.push(shape(frag.querySelectorAll('.c')));"
        "out.push(shape(root.querySelectorAll('.c')));"
        "out.push(shape(list.querySelectorAll('.none')));"
        "const l=list.querySelectorAll('span');"
        "let forIn='';for(const k in l)forIn+=k+',';"
        "let iterated='';for(const n of l)iterated+=n.id;"
        "let each='';l.forEach((n,i,self)=>each+=i+n.id+(self===l));"
        "out.push(forIn,iterated,each,[...l.keys()].join(''),"
        "[...l.values()].map(n=>n.id).join(''),"
        "[...l.entries()].map(e=>e[0]+e[1].id).join(''));"
        "out.push(String(l.item(0)===l[0]&&l.item(2)===l[2]"
        "&&l.item(3)===null&&l.item(-1)===null&&l.item('1')===l[1]"
        "&&l.item(4294967297)===l[1]&&l[3]===undefined));"
        "out.push(String(l[Symbol.iterator]===NodeList.prototype[Symbol.iterator]"
        "&&l.item===NodeList.prototype.item"
        "&&!Object.prototype.hasOwnProperty.call(l,'item')));"
        "out.push(String(list.querySelectorAll('span')!==l"
        "&&list.querySelectorAll('span')[0]===l[0]));"
        "l[0]=null;l.length=9;l[7]=1;"
        "out.push(l[0].id+l.length+l[7]+delete l[1]+l.length);"
        "const late=document.createElement('span');list.appendChild(late);"
        "out.push(String(list.querySelectorAll('span').length)+"
        "document.querySelectorAll('#list span').length);"
        "const saved=NodeList.prototype.item;"
        "NodeList.prototype.item=function(){return 'page'};"
        "out.push(list.querySelectorAll('span').item(0));"
        "NodeList.prototype.item=saved;"
        "globalThis.pocSummary=out.join('\\n');})()",
        "0,1,2,length|0:-ecundefined;1:-ecundefined;2:-ecundefined;length:--cundefined;|0,1,2|0|true|true|false|[object NodeList]|true|false\n"
        "0,1,2,length|0:-ecundefined;1:-ecundefined;2:-ecundefined;length:--cundefined;|0,1,2|0|true|true|false|[object NodeList]|true|false\n"
        "0,length|0:-ecundefined;length:--cundefined;|0|0|true|true|false|[object NodeList]|true|false\n"
        "0,1,length|0:-ecundefined;1:-ecundefined;length:--cundefined;|0,1|0|true|true|false|[object NodeList]|true|false\n"
        "length|length:--cundefined;||0|true|true|false|[object NodeList]|true|false\n"
        "0,1,2,\n"
        "abc\n"
        "0atrue1btrue2ctrue\n"
        "012\n"
        "abc\n"
        "0a1b2c\n"
        "true\n"
        "true\n"
        "true\n"
        "a31true3\n"
        "44\n"
        "page"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* The list is built in the native call: no bootstrap copy that defines
   each entry through the page-replaceable Object.defineProperty (a page
   could count those calls, and lit's @queryAll pays them on every read). */
static int test_query_all_builds_list_natively(void)
{
    puts("test: querySelectorAll defines no entries through script");
    BridgePage page;
    CHECK(bridge_page_open(&page, bridge_page_html));
    CHECK(bridge_page_eval(&page,
        "(()=>{const define=Object.defineProperty;let calls=0;"
        "Object.defineProperty=function(o,k,d){calls++;"
        "return define.call(this,o,k,d)};"
        "let total=0;try{"
        "total+=document.getElementById('cells').querySelectorAll('.cell')"
        ".length;total+=document.querySelectorAll('span').length;"
        "}finally{Object.defineProperty=define}"
        "globalThis.pocSummary=total+':'+calls;})()",
        "7:0"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* A page that removes its <head> while it is still being parsed: the
   parser goes on inserting "after head" elements into that removed head
   (as the HTML parsing algorithm says). Replacing the root's children
   after load detaches the parser's head with no wrapper, which used to
   destroy it at once while Lexbor still pointed at it; a later meta CSP
   insertion reads that pointer. Freed Lexbor memory is not poisoned, so
   this checks the path runs and answers as a browser would, not the
   read itself. */
static int test_removed_head_outlives_parse(void)
{
    puts("test: a head removed during parsing stays usable to the parser");
    BridgePage page;
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><head><title>A</title></head>"
        "<script>document.head.remove();globalThis.seen=[];</script>"
        "<script>seen.push(String(document.head))</script>"
        "<meta id=m name=x><link id=l rel=x><title>B</title>"
        "<body><p id=p>x</p></body></html>"));
    CHECK(bridge_page_eval(&page,
        "globalThis.pocSummary=seen.join()+'|'+document.getElementById('m')"
        "+'|'+document.getElementById('l')+'|'+document.title+'|'"
        "+document.getElementById('p').id+'|'+document.head",
        "null|null|null||p|null"));
    CHECK(bridge_page_eval(&page,
        "(()=>{document.documentElement.innerHTML='<body><p id=q></p></body>';"
        "const m=document.createElement('meta');m.httpEquiv="
        "'Content-Security-Policy';m.content=\"img-src 'none'\";"
        "document.body.append(m);"
        "globalThis.pocSummary=String(document.querySelectorAll('meta')"
        ".length)})()", "1"));
    CHECK(bridge_page_close(&page));
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><head><title>A</title></head>"
        "<body><p id=p>x</p></body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{document.documentElement.innerHTML='<body><p id=q></p></body>';"
        "const m=document.createElement('meta');m.httpEquiv="
        "'Content-Security-Policy';m.content=\"img-src 'none'\";"
        "document.body.append(m);document.title='C';"
        "globalThis.pocSummary=document.head+'|'+document.title})()",
        "[object HTMLHeadElement]|C"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* A node registered while the handle table has no free slot (each new
   node while a page builds) does not read the whole free-slot bitmap to
   find that out: lit's template walks register thousands. */
static int test_new_nodes_skip_full_slot_search(void)
{
    puts("test: new nodes do not search a full handle table");
    BridgePage page;
    CHECK(bridge_page_open(&page, bridge_page_html));
    ScriptResult *result = &page.session.page.script_result;
    size_t words = result->dom_handle_slot_search_words;
    size_t reuses = result->dom_handle_slot_reuses;
    CHECK(bridge_page_eval(&page,
        "(()=>{globalThis.kept=[];for(let i=0;i<3000;i++)"
        "kept.push(document.createElement('p'));"
        "globalThis.pocSummary=String(kept.length);})()", "3000"));
    CHECK(result->dom_handle_slot_search_words - words < 3000);
    CHECK(result->dom_handle_slot_reuses == reuses);
    CHECK(bridge_page_close(&page));
    return 0;
}

/* Queries from the document or a shadow root never see into a shadow tree
   below them, whichever query, and a light-DOM node after a shadow tree too
   large for one walk (DOM_TRAVERSAL_VISIT_LIMIT nodes) is still found: the
   walk steps over the tree instead of through it. */
static int test_query_steps_over_shadow_trees(void)
{
    puts("test: queries step over shadow trees");
    BridgePage page;
    CHECK(bridge_page_open(&page, bridge_page_html));
    CHECK(bridge_page_eval(&page,
        "(()=>{const out=[];const ids=l=>[...l].map(n=>n.id).join(',');"
        "const host=document.getElementById('host');"
        "const root=host.attachShadow({mode:'open'});"
        "root.innerHTML='<span class=c id=s1>s</span><div id=inner></div>';"
        "const inner=root.getElementById('inner').attachShadow({mode:'open'});"
        "inner.innerHTML='<span class=c id=s2></span>';"
        "const spans=document.getElementsByTagName('span');"
        "out.push(ids(document.querySelectorAll('.c'))+'|'"
        "+ids(root.querySelectorAll('.c'))+'|'+ids(inner.querySelectorAll("
        "'span'))+'|'+spans.length+'|'+document.getElementById('s1')+'|'"
        "+root.getElementById('s1').id+'|'+document.querySelector('#s2')+'|'"
        "+root.querySelector('span:last-of-type').id+'|'"
        "+document.getElementsByClassName('c').length);"
        "const late=document.createElement('span');late.className='c';"
        "late.id='d';host.after(late);"
        "out.push(spans.length+'|'+ids(document.querySelectorAll('.c')));"
        "const big=document.createElement('x-big');document.body.append(big);"
        "big.attachShadow({mode:'open'}).innerHTML="
        "'<i>'+'<b></b>'.repeat(33000)+'</i>';"
        "const after=document.createElement('b');after.className='late';"
        "after.id='e';big.after(after);"
        "out.push(document.querySelectorAll('.late').length+'|'"
        "+document.querySelector('b.late')?.id+'|'"
        "+document.getElementsByClassName('late').length+'|'"
        "+document.getElementsByTagName('b').length+'|'"
        "+document.getElementById('e')?.id+'|'+spans.length);"
        "globalThis.pocSummary=out.join('\\n');})()",
        "a,b,c|s1|s2|3|null|s1|null|s1|3\n"
        "4|a,b,c,d\n"
        "1|e|1|1|e|4"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* getBoundingClientRect (and offsetWidth/offsetHeight over it) reads the
   native geometry into a private array: no result object per call, which
   IA's per-frame cell measurement and ResizeObserver pay thousands of times.
   Other geometry readers still take the object. */
static int test_bounding_rect_builds_no_geometry_object(void)
{
    puts("test: getBoundingClientRect builds no geometry object");
    BridgePage page;
    CHECK(bridge_page_open(&page, bridge_page_html));
    ScriptResult *result = &page.session.page.script_result;
    CHECK(bridge_page_eval(&page,
        "(()=>{const cells=[...document.querySelectorAll('.cell')];"
        "let sum=0;for(let i=0;i<10;i++)for(const c of cells)"
        "sum+=c.offsetHeight+c.getBoundingClientRect().width;"
        "globalThis.pocSummary=String(sum);})()",
        "6510"));
    size_t queries = result->geometry_queries;
    size_t objects = result->geometry_result_objects;
    CHECK(bridge_page_eval(&page,
        "(()=>{const cells=[...document.querySelectorAll('.cell')];"
        "let sum=0;for(let i=0;i<10;i++)for(const c of cells)"
        "sum+=c.offsetHeight+c.getBoundingClientRect().width;"
        "globalThis.pocSummary=String(sum);})()",
        "6510"));
    CHECK(result->geometry_queries - queries >= 60);
    CHECK(result->geometry_result_objects == objects);
    CHECK(bridge_page_eval(&page,
        "globalThis.pocSummary=String(document.getElementById('cells')"
        ".scrollHeight)", "51"));
    CHECK(result->geometry_result_objects == objects + 1);
    CHECK(bridge_page_close(&page));
    return 0;
}

/* TreeWalker over cloned template content the way lit walks it: one
   document-rooted walker (SHOW_ELEMENT | SHOW_COMMENT) moved onto each
   clone. The walk is live (a node removed or inserted between steps is
   observed), passes over text without wrapping it, and stops at the end of
   the clone. Filter callbacks see nodes in tree order with whatToShow
   applied first, REJECT skips a subtree and SKIP only the node, a throwing
   filter propagates and leaves the walker usable, and a reentrant step is
   an InvalidStateError. */
static int test_tree_walker_semantics(void)
{
    puts("test: TreeWalker steps keep their observable semantics");
    BridgePage page;
    CHECK(bridge_page_open(&page, bridge_page_html));
    CHECK(bridge_page_eval(&page,
        "(()=>{const out=[];const t=document.createElement('template');"
        "t.innerHTML='<div id=d1><!--c1--><span id=s1>x</span><!--c2--></div>"
        "text<p id=p1><b id=b1></b></p><!--c3-->';"
        "const name=n=>n===null?'null':n.nodeType===8?'#'+n.data"
        ":n.nodeType===11?'frag':n===document?'doc':n.id;"
        "const w=document.createTreeWalker(document,129);"
        "const walk=(f,mutate)=>{w.currentNode=f;const seen=[];"
        "for(let n=w.nextNode(),i=0;n&&i<64;n=w.nextNode(),i++){"
        "seen.push(name(n));if(mutate)mutate(n)}return seen.join(' ')};"
        "const f1=document.importNode(t.content,true);"
        "out.push(walk(f1));"
        "out.push(String(w.currentNode===f1.lastChild)+name(w.root));"
        "out.push(walk(f1));"
        "const f2=document.importNode(t.content,true);"
        "out.push(walk(f2,n=>{if(n.id==='s1')n.nextSibling.remove();"
        "if(n.id==='p1')n.appendChild(document.createComment('late'))}));"
        "const f3=document.importNode(t.content,true);"
        "out.push(walk(f3,n=>{if(n.id==='d1')n.remove()}));"
        "const f4=document.importNode(t.content,true);"
        "w.currentNode=f4.querySelector('#s1');"
        "out.push(name(w.nextNode())+','+name(w.previousNode())+','"
        "+name(w.previousNode())+','+name(w.parentNode())+','"
        "+name(w.firstChild())+','+name(w.nextSibling())+','"
        "+name(w.lastChild()));"
        "w.currentNode=document;"
        "const calls=[];const f5=document.importNode(t.content,true);"
        "const fw=document.createTreeWalker(f5,NodeFilter.SHOW_ELEMENT,"
        "{acceptNode(n){calls.push(name(n)+':'+(this===undefined));"
        "return n.id==='d1'?NodeFilter.FILTER_REJECT:n.id==='p1'?"
        "NodeFilter.FILTER_SKIP:NodeFilter.FILTER_ACCEPT}});"
        "const accepted=[];for(let n;(n=fw.nextNode());)accepted.push(name(n));"
        "out.push(accepted.join(' ')+'|'+calls.join(' '));"
        "let thrown='';const tw=document.createTreeWalker(f5,1,"
        "n=>{if(n.id==='b1')throw new Error('boom');return 1});"
        "const tseen=[];try{for(let n;(n=tw.nextNode());)tseen.push(name(n))}"
        "catch(e){thrown=e.message}"
        "const after=name(tw.currentNode);tw.currentNode=f5.lastChild;"
        "out.push(tseen.join(' ')+'|'+thrown+'|'+after"
        "+'|'+name(tw.nextNode()));"
        "let inner='';const rw=document.createTreeWalker(f5,1,"
        "n=>{try{rw.nextNode()}catch(e){inner=e.name}return 1});"
        "rw.nextNode();out.push(inner);"
        "const fn=document.createTreeWalker(f5,1,function(n){"
        "return this===undefined?1:2});out.push(name(fn.nextNode()));"
        "out.push(String(w instanceof TreeWalker)+Object.prototype.toString"
        ".call(w)+Object.getOwnPropertyNames(w).length+w.whatToShow"
        "+(w.filter===null));"
        "globalThis.pocSummary=out.join('\\n');})()",
        "d1 #c1 s1 #c2 p1 b1 #c3\n"
        "truedoc\n"
        "d1 #c1 s1 #c2 p1 b1 #c3\n"
        "d1 #c1 s1 p1 b1 #late #c3\n"
        "d1 #c1 s1 #c2\n"
        "#c2,s1,#c1,d1,#c1,s1,null\n"
        "b1|d1:false p1:false b1:false\n"
        "d1 s1 p1|boom|p1|null\n"
        "InvalidStateError\n"
        "null\n"
        "true[object TreeWalker]0129true"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* offsetWidth/offsetHeight are the rounded getBoundingClientRect() box, and
   follow a page's replacement of that method (on the prototype or the
   element; the per-interface layer shadows Element.prototype's), of
   DOMRect, or of the geometry reader underneath; a style write or
   insertion between reads is seen by the next read; a detached or
   display:none element reads 0. */
static int test_offset_geometry_semantics(void)
{
    puts("test: offset geometry keeps its observable semantics");
    BridgePage page;
    CHECK(bridge_page_open(&page, bridge_page_html));
    CHECK(bridge_page_eval(&page,
        "(()=>{const out=[];const cells=[...document.querySelectorAll('.cell')];"
        "out.push(cells.map(c=>c.offsetHeight+'/'+c.offsetWidth).join(' '));"
        "out.push(String(cells.every(c=>c.offsetHeight===Math.floor("
        "c.getBoundingClientRect().height+0.5))));"
        "cells[0].style.height='50px';out.push(String(cells[0].offsetHeight));"
        "const extra=document.createElement('div');extra.style.height='7px';"
        "cells[1].before(extra);out.push(extra.offsetHeight+','+"
        "cells[1].getBoundingClientRect().top+','+cells[0].offsetHeight);"
        "extra.remove();out.push(extra.offsetHeight+','+extra.offsetWidth);"
        "const proto=Element.prototype,saved=proto.getBoundingClientRect;"
        "let seen=0;proto.getBoundingClientRect=function(){seen++;"
        "return{height:41.6,width:3.4}};"
        "out.push(cells[1].offsetHeight+','+cells[1].offsetWidth+','+seen);"
        "proto.getBoundingClientRect=saved;"
        "cells[1].getBoundingClientRect=()=>({height:-2.5,width:NaN});"
        "out.push(cells[1].offsetHeight+','+cells[1].offsetWidth+','"
        "+cells[0].offsetHeight);delete cells[1].getBoundingClientRect;"
        "const Rect=DOMRect;let made=0;globalThis.DOMRect=class{"
        "constructor(x,y,w,h){made++;this.width=w}get height(){return 77}};"
        "out.push(cells[1].offsetHeight+','+cells[1].offsetWidth+','+made);"
        "globalThis.DOMRect=Rect;"
        "out.push(cells[1].offsetHeight+','+(cells[1].getBoundingClientRect()"
        " instanceof DOMRect));"
        "cells[1].__tilefinchGeometryValue=()=>({x:1,y:2,authoritative:1,"
        "width:3,height:4.4});{const r=cells[1].getBoundingClientRect();"
        "out.push(r.x+','+r.y+','+r.width+','+r.height+','"
        "+cells[1].offsetHeight+','+cells[0].offsetHeight)}"
        "delete cells[1].__tilefinchGeometryValue;"
        "out.push(cells[1].offsetHeight+','+cells.map(c=>{"
        "const r=c.getBoundingClientRect();return[r.x,r.y,r.width,r.height]"
        ".join(':')}).join(' '));"
        "globalThis.pocSummary=out.join('\\n');})()",
        "20/200 31/200 0/200 0/0\n"
        "true\n"
        "50\n"
        "7,79,50\n"
        "0,0\n"
        "31,200,0\n"
        /* a getBoundingClientRect the page puts on one element is not the
           interface's, which the offset properties read */
        "31,200,50\n"
        /* a page's replacement of the DOMRect global is not the class the
           browser builds its rectangles with */
        "31,200,0\n"
        "31,true\n"
        /* nor is a page's own __tilefinchGeometryValue the bridge's */
        "8,72,200,31,31,50\n"
        "31,8:22:200:50 8:72:200:31 8:103:200:0 0:0:0:0"));
    CHECK(bridge_page_close(&page));
    return 0;
}

static int test_stream_dom_fast_paths(void)
{
    puts("test: fast wrap, localName cache, MutationObserver mask, Range delete, and text style invariance");
    static const char *html =
        "<!doctype html><html><head><style id=st>"
        ".box{color:rgb(1,2,3)}.box:empty{color:rgb(9,8,7)}"
        "</style></head><body>"
        "<div id=box class=box>hi</div>"
        "<div id=rhost><!--s--><p id=p1>a<b>b</b></p><span id=s1>c</span><!--e--></div>"
        "<div id=fhost></div>"
        "</body></html>";
    BridgePage page;
    CHECK(bridge_page_open(&page, html));
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        "const out=[];"
        /* 1. Fast wrapper prototypes + fallback (SVG, custom element, unknown). */
        "const d=document.createElement('div'),sp=document.createElement('span'),"
        "tx=document.createTextNode('t'),cm=document.createComment('c'),"
        "fr=document.createDocumentFragment(),"
        "svg=document.createElementNS('http://www.w3.org/2000/svg','linearGradient'),"
        "up=document.createElementNS('http://www.w3.org/1999/xhtml','DIV'),"
        "pr=document.createElementNS('http://www.w3.org/1999/xhtml','h:div'),"
        "ce=document.createElement('x-widget');"
        "out.push([d instanceof HTMLDivElement,sp instanceof HTMLSpanElement,"
        "tx instanceof Text,cm instanceof Comment,fr instanceof DocumentFragment,"
        "svg instanceof SVGElement,up instanceof HTMLUnknownElement,"
        "pr instanceof HTMLDivElement,ce instanceof HTMLElement].join(','));"
        /* 2. localName cache preserves HTML lowercase and XML/SVG case. */
        "out.push([d.localName,d.localName,sp.localName,svg.localName,up.localName,pr.localName].join(','));"
        /* 3. Non-empty->non-empty text keeps cascade style; :empty still invalidates. */
        "const box=document.getElementById('box'),st=document.getElementById('st');"
        "const c1=getComputedStyle(box).color;"
        "box.firstChild.data='hello world';"
        "const c2=getComputedStyle(box).color;"
        "box.firstChild.data='';"
        "const c3=getComputedStyle(box).color;"
        "box.firstChild.data='back';"
        "const c4=getComputedStyle(box).color;"
        "box.textContent='still';"
        "const c5=getComputedStyle(box).color;"
        "st.textContent='.box{color:rgb(4,5,6)}.box:empty{color:rgb(9,8,7)}';"
        "out.push([c1,c2,c3,c4,c5].join('|'));"
        /* 4. MutationObserver global interest mask + dynamic observe/disconnect. */
        "const cl=[],at=[];"
        "const mo1=new MutationObserver(rs=>{for(const r of rs)cl.push(r.type)});"
        "mo1.observe(box,{childList:true});"
        "box.setAttribute('data-k','1');box.style.opacity='0.9';box.firstChild.data='still2';"
        "const mo2=new MutationObserver(rs=>{for(const r of rs)at.push(r.attributeName+':'+r.oldValue)});"
        "mo2.observe(box,{attributes:true,attributeOldValue:true});"
        "box.setAttribute('data-k','2');box.style.opacity='0.8';"
        "const r2=mo2.takeRecords();for(const r of r2)at.push(r.attributeName+':'+r.oldValue);"
        "mo2.disconnect();"
        "box.setAttribute('data-k','3');"
        "out.push(mo1.takeRecords().length+'|'+at.join(','));"
        /* 5. Direct Range.deleteContents (character data, same-parent, cross-element). */
        "const rhost=document.getElementById('rhost');"
        "const cr=document.createRange();cr.setStart(box.firstChild,1);cr.setEnd(box.firstChild,5);cr.deleteContents();"
        "const xr=document.createRange();xr.setStart(rhost.querySelector('#p1').firstChild,1);"
        "xr.setEnd(rhost.querySelector('#s1').firstChild,1);xr.deleteContents();"
        "const sr=document.createRange();sr.setStartAfter(rhost.firstChild);sr.setEndBefore(rhost.lastChild);sr.deleteContents();"
        "out.push(box.textContent+'|'+rhost.childNodes.length+'|'+rhost.firstChild.data+','+rhost.lastChild.data);"
        /* 6. appendChild(DocumentFragment) fast path + childList mutation record. */
        "const fh=document.getElementById('fhost'),flog=[];"
        "const mof=new MutationObserver(rs=>{for(const r of rs)flog.push(r.addedNodes.length+'/'+r.removedNodes.length)});"
        "mof.observe(fh,{childList:true});"
        "const df=document.createDocumentFragment();"
        "for(let i=0;i<4;i++){const x=document.createElement('span');x.textContent=String(i);df.appendChild(x);}"
        "mof.observe(df,{childList:true});"
        "fh.appendChild(df);"
        "for(const r of mof.takeRecords())flog.push(r.addedNodes.length+'/'+r.removedNodes.length);"
        "out.push(fh.textContent+'|'+df.childNodes.length+'|'+flog.join(','));"
        "globalThis.pocSummary=out.join('\\n');})()",
        "true,true,true,true,true,true,true,true,true\n"
        "div,div,span,linearGradient,DIV,div\n"
        "rgb(1, 2, 3)|rgb(1, 2, 3)|rgb(9, 8, 7)|rgb(1, 2, 3)|rgb(1, 2, 3)\n"
        "0|data-k:1,style:opacity: 0.9;\n"
        "s2|2|s,e\n"
        "0123|0|0/4,4/0"));
    /* After the turn's stylesheet rebuild, <style> textContent takes effect. */
    CHECK(navigation_relayout(&page.session));
    CHECK(bridge_page_eval(&page,
        "globalThis.pocSummary=getComputedStyle(document.getElementById('box')).color;",
        "rgb(4, 5, 6)"));
    /* Range.deleteContents through partially contained levels three deep
       on each side; the range ends collapsed between the two paragraphs. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const h=document.createElement('div');document.body.appendChild(h);"
        "h.innerHTML='<p><b>xy<i>12</i></b>z</p><p><u>ab<s>cd</s></u>ef</p>';"
        "const r=document.createRange();"
        "r.setStart(h.querySelector('i').firstChild,1);"
        "r.setEnd(h.querySelector('s').firstChild,1);r.deleteContents();"
        "globalThis.pocSummary=[h.innerHTML,r.startContainer===h,r.startOffset,"
        "r.collapsed].join('|')})()",
        "<p><b>xy<i>1</i></b></p><p><u><s>d</s></u>ef</p>|true|1|true"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* A frame inserted through a DocumentFragment (appendChild, insertBefore
   and every method built on them) or before a sibling loads its srcdoc,
   as one appended alone does. */
static int test_fragment_insertion_loads_frames(void)
{
    puts("test: frames inserted through a fragment or before a sibling load");
    BridgePage page;
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><body><p id=x>x</p></body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{const b=document.body,x=document.getElementById('x'),F=[],"
        "mk=id=>{const i=document.createElement('iframe');i.srcdoc=id;"
        "F.push(i);return i},"
        "frag=id=>{const f=document.createDocumentFragment();"
        "f.appendChild(mk(id));return f},"
        "spare=()=>b.appendChild(document.createElement('div'));"
        "b.appendChild(frag('a'));b.insertBefore(frag('b'),x);"
        "b.insertBefore(mk('c'),x);b.append(frag('d'));b.prepend(frag('e'));"
        "x.before(frag('f'));x.after(frag('g'));b.append(mk('h'),mk('i'));"
        "spare().replaceWith(frag('j'));spare().replaceChildren(frag('k'));"
        "globalThis.pocSummary=F.map(i=>{const w=i.contentWindow,"
        "d=w&&w.document;return d&&d.body?d.body.textContent:'-'}).join()})()",
        "a,b,c,d,e,f,g,h,i,j,k"));
    /* So do the frames inside an inserted element, however it is inserted,
       in tree order; and a script moved in with a frame runs after the
       frame loaded, as one inserted after it does. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const b=document.body,x=document.getElementById('x'),F=[],"
        "text=i=>{const w=i.contentWindow,d=w&&w.document;"
        "return d&&d.body?d.body.textContent:'-'},"
        "mk=id=>{const i=document.createElement('iframe');i.srcdoc=id;"
        "F.push(i);return i},"
        "wrap=(...ids)=>{const w=document.createElement('div');"
        "for(const id of ids)w.appendChild(document.createElement('p'))"
        ".appendChild(mk(id));return w},"
        "frag=(...n)=>{const f=document.createDocumentFragment();"
        "f.append(...n);return f},"
        "spare=()=>b.appendChild(document.createElement('div'));"
        "b.appendChild(wrap('a','b'));b.insertBefore(wrap('c'),x);"
        "b.appendChild(frag(wrap('d'),wrap('e')));"
        "b.insertBefore(frag(wrap('f')),x);b.append(wrap('g'));"
        "x.after(wrap('h'));spare().replaceWith(wrap('i'));"
        "spare().replaceChildren(wrap('j'));"
        "const loose=wrap('k');const before=text(F[F.length-1]);"
        "b.appendChild(loose);"
        "const s=document.createElement('script');globalThis.frameSeen=F;"
        "globalThis.frameText=text;"
        "s.textContent='globalThis.frameOrder=frameText("
        "frameSeen[frameSeen.length-1])';"
        "b.appendChild(frag(s,wrap('l')));"
        "globalThis.pocSummary=[F.map(text).join(),before,frameOrder]"
        ".join('|')})()",
        "a,b,c,d,e,f,g,h,i,j,k,l|-|l"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* A dir=auto element takes its direction from the first strong character
   of the text below it, so a text write that keeps every selector match can
   still restyle it and, through inheritance, its subtree; the text may sit
   several levels down. Computed style and the laid-out line both follow. */
static int test_auto_direction_follows_text(void)
{
    puts("test: dir=auto direction follows text writes below it");
    static const char *html =
        "<!doctype html><html><head><style>body{margin:0}"
        "p,div{width:400px;margin:0}</style></head><body>"
        "<p id=own dir=auto>hello</p>"
        "<div id=anc dir=auto><span><b id=deep>hello</b></span></div>"
        "<div id=grow dir=auto><span id=gs></span></div>"
        "<p id=plain>hello</p>"
        "</body></html>";
    BridgePage page;
    CHECK(bridge_page_open(&page, html));
    CHECK(bridge_page_eval(&page,
        "(()=>{const out=[],$=(i)=>document.getElementById(i),"
        "dir=(i)=>getComputedStyle($(i)).direction;"
        "const own=$('own'),deep=$('deep'),plain=$('plain');"
        "const he='\\u05e9\\u05dc\\u05d5\\u05dd';"
        /* Retained styles first: the writes below must drop them. */
        "out.push([dir('own'),dir('anc'),dir('deep'),dir('grow'),dir('gs'),dir('plain')].join());"
        "own.firstChild.data=he;deep.firstChild.data=he;plain.firstChild.data=he;"
        "out.push([dir('own'),dir('anc'),dir('deep'),dir('plain')].join());"
        "own.textContent='hello '+he;deep.textContent=he+' hello';"
        "out.push([dir('own'),dir('anc'),dir('deep')].join());"
        "own.textContent='hello';deep.firstChild.data='hello';"
        "out.push([dir('own'),dir('anc'),dir('deep')].join());"
        /* A text node appended (a child-list change) two levels down. */
        "$('gs').appendChild(document.createTextNode(he));"
        "out.push([dir('grow'),dir('gs')].join());"
        "deep.firstChild.data=he;"
        "globalThis.pocSummary=out.join('|');})()",
        "ltr,ltr,ltr,ltr,ltr,ltr|rtl,rtl,rtl,ltr|ltr,rtl,rtl|ltr,ltr,ltr|"
        "rtl,rtl"));
    /* The line lays out in the new direction: right-aligned in its box. */
    CHECK(navigation_relayout(&page.session));
    CHECK(bridge_page_eval(&page,
        "(()=>{const b=document.getElementById('deep').getBoundingClientRect();"
        "const r=b.right>390&&b.left>200;"
        "document.getElementById('deep').firstChild.data='hello';"
        "const a=document.getElementById('deep').getBoundingClientRect();"
        "globalThis.pocSummary=r+','+(a.left<10)+','"
        "+getComputedStyle(document.getElementById('anc')).direction;})()",
        "true,true,ltr"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* A control changes the form's match, including rules selecting a sibling
   outside the form. Read both caches between writes in the same turn. */
static bool open_cached_form(BridgePage *page, const char *html)
{
    /* Small documents do not allocate the retained layout cache. */
    char body[4096];
    size_t n = strlen(html);
    if (n >= sizeof(body) - 260 * 7) return false;
    memcpy(body, html, n);
    for (unsigned i = 0; i < 260; i++, n += 7) memcpy(body + n, "<b></b>", 7);
    body[n] = 0;
    return bridge_page_open(page, body) && page->session.page.layout_reuse;
}

static int test_form_style_reach(void)
{
    BridgePage page;
    static const char *cases[][3] = {
        {"<div id=p><input required></div>", "p.textContent='gone'", "80px:80,40px:40"},
        {"<select required id=p><option value='' selected>Pick</option>"
         "<option value=yes>Yes</option></select>", "p.value='yes'", "80px:80,40px:40"},
        {"<fieldset disabled id=p><legend><input required></legend></fieldset>",
         "p.insertBefore(document.createElement('legend'),p.firstChild)", "80px:80,40px:40"},
        {"<div id=p><p><input required></p></div>", "p.innerHTML='<b>x</b>'", "80px:80,40px:40"},
        {"<div id=p>x</div>", "p.innerHTML='<p><input required></p>'", "40px:40,80px:80"},
        {"<textarea required id=p></textarea>", "p.textContent='text'", "80px:80,40px:40"},
        /* Text moved out of a control, within the page. */
        {"<textarea required id=p>x</textarea>",
         "b.nextElementSibling.append(p.firstChild)", "40px:40,80px:80"},
        /* A list box chooses no first option. */
        {"<select required multiple id=p><option value=yes>Yes</option></select>",
         "p.removeAttribute('multiple')", "80px:80,40px:40"},
        {"<select required id=p><option value=''>pick</option><option value=''>real</option></select>",
         "p.selectedIndex=1", "80px:80,40px:40"},
        {"<input required id=p>",
         "p.setAttribute('form','absent')", "80px:80,40px:40"},
        {"<input required id=p>",
         "p.form.id='owner';p.setAttribute('form','owner');document.body.appendChild(p)",
         "80px:80,80px:80"},
        /* One script turn: a control comes, is laid out, and goes. */
        {"<div id=p></div>", "const c=document.createElement('input');"
         "c.required=true;p.append(c);const seen=read();c.remove();"
         "if(seen!=='80px:80')throw Error(seen)", "40px:40,40px:40"}
    };
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); i++) {
        char html[512], script[512];
        snprintf(html, sizeof(html), "<!doctype html><style>#badge{width:40px}"
            "form:invalid + #badge{width:80px}</style>"
            "<form>%s</form><div id=badge></div>", cases[i][0]);
        snprintf(script, sizeof(script), "(()=>{const p=document.getElementById('p'),"
            "b=document.getElementById('badge'),"
            "read=()=>getComputedStyle(b).width+':'+b.offsetWidth;"
            "const before=read();%s;pocSummary=before+','+read();})()", cases[i][1]);
        CHECK(open_cached_form(&page, html));
        CHECK(bridge_page_eval(&page, script, cases[i][2]));
        CHECK(bridge_page_close(&page));
    }
    /* Content without a control moves no control's state: the styles the
       page keeps stay. */
    CHECK(open_cached_form(&page,
        "<!doctype html><style>form:invalid + #badge{width:80px}</style>"
        "<form><input required></form><div id=badge></div>"
        "<div><div id=p><i>x</i></div></div>"));
    CHECK(bridge_page_eval(&page, "pocSummary=''+badge.offsetWidth", "80"));
    static const char *plain[] = {
        "p.textContent='a'", "p.innerHTML='<i>b</i><i>c</i>'",
        "p.firstChild.remove()"
    };
    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++) {
        char script[128];
        LayoutReuseStats before, after;
        layout_reuse_cache_stats(page.session.page.layout_reuse, &before);
        snprintf(script, sizeof(script),
                 "%s;pocSummary=''+badge.offsetWidth", plain[i]);
        CHECK(bridge_page_eval(&page, script, "80"));
        layout_reuse_cache_stats(page.session.page.layout_reuse, &after);
        if (after.style_misses - before.style_misses > 40)
            fprintf(stderr, "plain change %zu restyled %zu\n", i,
                    after.style_misses - before.style_misses);
        CHECK(after.full_resets == before.full_resets
              && after.style_misses - before.style_misses <= 40);
    }
    CHECK(bridge_page_close(&page));
    /* Reclaim the removed control before layout can consume the journal.
       The radio in the other section still lost its checked peer. */
    CHECK(open_cached_form(&page,
        "<!doctype html><style>#badge{width:40px}"
        "input:indeterminate+#badge{width:80px}</style>"
        "<section><input type=radio name=q><div id=badge></div></section>"
        "<aside><input type=radio name=q checked id=gone></aside>"));
    CHECK(bridge_page_eval(&page,
        "globalThis.peer=document.getElementById('badge');"
        "pocSummary=''+peer.offsetWidth;document.getElementById('gone').remove()", "40"));
    ScriptRuntime *rt = page.session.page.runtime;
    (void) script_runtime_gc_probe_us(rt);
    bool retired = false;
    for (unsigned i = 0; !retired && i < 8; i++) {
        ScriptResult result = {0};
        CHECK(script_runtime_evaluate_diagnostic(rt, "void 0", "tick", &result));
        (void) script_runtime_advance(rt, 16, 4, &result);
        ScriptMutationJournal *journal = script_runtime_pending_journal(rt);
        CHECK(journal && !journal->overflowed);
        for (size_t j = 0; j < journal->count; j++) {
            ScriptMutationRecord *r = &journal->records[j];
            retired |= r->kind == SCRIPT_MUTATION_CHILD_LIST && !r->node && r->scope;
        }
    }
    CHECK(retired);
    CHECK(bridge_page_eval(&page, "pocSummary=''+peer.offsetWidth", "80"));
    CHECK(bridge_page_close(&page));
    CHECK(bridge_page_open(&page,
        "<!doctype html><style>#badge{width:40px}"
        "form:invalid + #badge{width:80px}</style>"
        "<form><div><input id=field></div></form><div id=badge></div>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{const f=document.getElementById('field'),"
        "b=document.getElementById('badge'),"
        "read=()=>getComputedStyle(b).width+':'+b.offsetWidth;"
        "const out=[read()];f.setAttribute('required','');out.push(read());"
        "f.removeAttribute('required');out.push(read());"
        "globalThis.pocSummary=out.join();})()",
        "40px:40,80px:80,40px:40"));
    CHECK(bridge_page_close(&page));
    CHECK(bridge_page_open(&page,
        "<!doctype html><style>input{width:40px;box-sizing:border-box}"
        "input:indeterminate{width:80px;color:red}</style>"
        "<section><div><input type=radio name=q id=a></div></section>"
        "<aside><div id=target></div></aside>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{const a=document.getElementById('a'),"
        "p=document.getElementById('target'),"
        "read=()=>+(getComputedStyle(a).color==='rgb(255, 0, 0)');"
        "const t=document.createElement('input');t.type='radio';"
        "t.name='q';t.checked=true;const out=[read()];"
        "p.appendChild(t);out.push(read());t.remove();out.push(read());"
        "globalThis.pocSummary=out.join();})()",
        "1,0,1"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* A shadow root on a detached host (a feature probe) cannot change what
   renders, so it must not hold the page on the shadow-aware slow paths; it
   counts from the change that connects its host, and stops counting when
   the host leaves. Each state is checked against what lays out: shadow
   content, a named slot, an unslotted light child, a data-* rule only the
   shadow sheet tests, a nested root, and the same reads within one turn. */
static int test_shadow_roots_count_when_connected(void)
{
    puts("test: only connected shadow roots turn on the shadow paths");
    static const char *html =
        "<!doctype html><html><head><style>body{margin:0}"
        "#plain{height:20px}</style></head><body>"
        "<div id=plain></div><p id=after style='margin:0'>after</p>"
        "</body></html>";
    BridgePage page;
    CHECK(bridge_page_open(&page, html));
    ScriptRuntime *runtime = page.session.page.runtime;
    CHECK(!script_runtime_has_shadow_roots(runtime));
    CHECK(bridge_page_eval(&page,
        "(()=>{const h=document.createElement('div');"
        "const sr=h.attachShadow({mode:'open'});"
        "sr.innerHTML='<style>.x{height:10px}.x[data-big]{height:100px}"
        "::slotted(span){display:block;height:7px}</style>"
        "<div class=x id=x></div><div id=nest></div><slot name=s></slot>';"
        "const inner=sr.getElementById('nest').attachShadow({mode:'open'});"
        "inner.innerHTML='<div id=n style=\"height:3px\"></div>';"
        "const a=document.createElement('span');a.slot='s';a.textContent='A';"
        "const b=document.createElement('span');b.textContent='B';"
        "h.append(a,b);"
        "Object.assign(globalThis,{H:h,X:sr.getElementById('x'),A:a,B:b,"
        "N:inner.getElementById('n')});"
        /* A closed probe root on a detached div, dropped at once. */
        "const probe=document.createElement('div');"
        "probe.attachShadow({mode:'closed'}).innerHTML='<b>p</b>';"
        "globalThis.top_=()=>document.getElementById('after')"
        ".getBoundingClientRect().top;"
        "globalThis.pocSummary=String(top_());})()",
        "20"));
    CHECK(!script_runtime_has_shadow_roots(runtime));
    /* Connecting the host turns the paths on at once, and the same turn's
       geometry read sees the shadow content and the slotted child only. */
    CHECK(bridge_page_eval(&page,
        "(()=>{document.body.insertBefore(H,document.getElementById('after'));"
        "globalThis.pocSummary=top_()+','+B.getBoundingClientRect().height"
        "+','+getComputedStyle(A).height;})()",
        "40,0,7px"));
    CHECK(script_runtime_has_shadow_roots(runtime));
    CHECK(navigation_relayout(&page.session));
    /* A data-* write that only the shadow sheet tests, then slotting the
       other child: both lay out, in the same turn and after a relayout. */
    CHECK(bridge_page_eval(&page,
        "(()=>{X.setAttribute('data-big','');const t1=top_();"
        "B.slot='s';const t2=top_();"
        "globalThis.pocSummary=t1+','+t2;})()",
        "130,137"));
    CHECK(navigation_relayout(&page.session));
    CHECK(bridge_page_eval(&page,
        "globalThis.pocSummary=top_()+','+N.getBoundingClientRect().height;",
        "137,3"));
    /* Removed: the paths turn off; writes while detached; reconnected. */
    CHECK(bridge_page_eval(&page,
        "(()=>{H.remove();globalThis.pocSummary=String(top_());})()", "20"));
    CHECK(!script_runtime_has_shadow_roots(runtime));
    CHECK(navigation_relayout(&page.session));
    CHECK(bridge_page_eval(&page,
        "(()=>{X.removeAttribute('data-big');N.style.height='5px';"
        "globalThis.pocSummary=String(top_());})()", "20"));
    CHECK(navigation_relayout(&page.session));
    CHECK(bridge_page_eval(&page,
        "(()=>{document.body.appendChild(H);"
        "const p=document.getElementById('after');"
        "globalThis.pocSummary=H.getBoundingClientRect().height+','"
        "+(H.getBoundingClientRect().top-p.getBoundingClientRect().bottom)"
        "+','+getComputedStyle(B).height;})()",
        "29,0,7px"));
    CHECK(script_runtime_has_shadow_roots(runtime));
    CHECK(navigation_relayout(&page.session));
    CHECK(bridge_page_eval(&page,
        "globalThis.pocSummary=H.getBoundingClientRect().height+','"
        "+N.getBoundingClientRect().height;",
        "29,5"));
    CHECK(bridge_page_close(&page));
    /* A root attached to a host already in the document counts at once.
       (The parser keeps <template shadowrootmode> a template: there is no
       declarative shadow root to count.) */
    static const char *connected =
        "<!doctype html><html><body><div id=d></div>"
        "<p id=after style='margin:0'>a</p></body></html>";
    CHECK(bridge_page_open(&page, connected));
    CHECK(!script_runtime_has_shadow_roots(page.session.page.runtime));
    CHECK(bridge_page_eval(&page,
        "(()=>{const d=document.getElementById('d');"
        "d.attachShadow({mode:'open'}).innerHTML="
        "'<p style=\"margin:0;height:9px\"></p>';"
        "globalThis.pocSummary=String(document.getElementById('after')"
        ".getBoundingClientRect().top-d.getBoundingClientRect().top);})()",
        "9"));
    CHECK(script_runtime_has_shadow_roots(page.session.page.runtime));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* getComputedStyle keeps resolved var() values across reads; a write keeps
   those of elements its change cannot reach and drops the rest. Every step
   reads an untouched element too, so kept values are in play when the
   changed ones are read again: custom properties set inline on an ancestor,
   switched by class and sibling toggles, through :has(), through a chained
   var(), in a rule changed from CSSOM, and on an element replaced by a new
   one (whose address may be the old one's). */
static int test_computed_style_variables_follow_changes(void)
{
    puts("test: computed var() values follow custom-property changes");
    static const char *html =
        "<!doctype html><html><head><style id=st>"
        ":root{--c:rgb(1,1,1)}.a{--c:rgb(2,2,2)}.theme .x{--c:rgb(3,3,3)}"
        "#s1.on+#s2{--c:rgb(4,4,4)}.p:has(.mark){--c:rgb(5,5,5)}"
        ".t{color:var(--c)}.d{--d:var(--c)}.d .t2{color:var(--d)}"
        ".r{--c:rgb(7,7,7)}"
        "</style></head><body>"
        "<div id=outer><div id=mid><p id=t1 class=t>x</p></div></div>"
        "<div id=other><p id=t3 class=t>x</p></div>"
        "<div><i id=s1></i><p id=s2 class=t>x</p></div>"
        "<div class=p id=hp><span id=hs></span><p id=t4 class=t>x</p></div>"
        "<div id=dw><div id=dd class=d><p id=t5 class=t2>x</p></div></div>"
        "<div id=rw class=r><p id=t6 class=t>x</p></div>"
        "</body></html>";
    BridgePage page;
    CHECK(bridge_page_open(&page, html));
    CHECK(bridge_page_eval(&page,
        "(()=>{const out=[],$=(i)=>document.getElementById(i),"
        "c=(i)=>getComputedStyle($(i)).color.replace(/rgb\\((\\d), \\d, \\d\\)/,'$1'),"
        "row=(...ids)=>out.push(ids.map(c).join(''));"
        "row('t1','t3','s2','t4','t5','t6');"
        "$('outer').style.setProperty('--c','rgb(9,9,9)');row('t1','t3');"
        "$('mid').className='a';row('t1','t3');"
        "$('outer').removeAttribute('style');$('mid').className='';"
        "$('outer').className='theme';$('t1').classList.add('x');row('t1','t3');"
        "$('outer').className='';row('t1','t3');"
        "$('s1').className='on';row('s2','t3');"
        "$('s1').className='';row('s2','t3');"
        "$('hs').className='mark';row('t4','t3');"
        "$('hs').className='';row('t4','t3');"
        "$('dw').style.setProperty('--c','rgb(8,8,8)');row('t5','t3');"
        "$('dw').removeAttribute('style');row('t5','t3');"
        /* Replaced by a new element of another class, at the same place. */
        "const old=$('t6');old.remove();"
        "const n=document.createElement('p');n.id='t6';n.className='t';"
        "$('rw').className='';$('rw').appendChild(n);row('t6','t3');"
        "globalThis.pocSummary=out.join('|');})()",
        "111117|91|21|31|11|41|11|51|11|81|11|11"));
    /* A rule's custom property changed through CSSOM, read after the
       owner's relayout takes the sheet change. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const r=[...document.getElementById('st').sheet.cssRules]"
        ".find(x=>x.selectorText==='.a');"
        "document.getElementById('mid').className='a';"
        "const before=getComputedStyle(document.getElementById('t1')).color;"
        "r.style.setProperty('--c','rgb(6,6,6)');"
        "globalThis.pocSummary=before;})()",
        "rgb(2, 2, 2)"));
    CHECK(navigation_relayout(&page.session));
    CHECK(bridge_page_eval(&page,
        "globalThis.pocSummary=getComputedStyle(document.getElementById('t1'))"
        ".color+'|'+getComputedStyle(document.getElementById('t3')).color;",
        "rgb(6, 6, 6)|rgb(1, 1, 1)"));
    CHECK(bridge_page_close(&page));
    return 0;
}

static int test_detached_native_interop_and_template_display(void)
{
    puts("test: detached parent <-> native node interop and <template>/<input type=hidden> UA display");
    static const char *html =
        "<!doctype html><html><body>"
        "<template id=tpl><span>hidden</span></template>"
        "<input id=hid type=hidden value=a>"
        "</body></html>";
    BridgePage page;
    CHECK(bridge_page_open(&page, html));
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        "const out=[];"
        /* 1. UA display:none on <template> and <input type=hidden>. */
        "const tpl=document.getElementById('tpl'),hid=document.getElementById('hid');"
        "out.push(getComputedStyle(tpl).display+','+getComputedStyle(hid).display);"
        "hid.value='b';"
        "out.push(hid.value);"
        /* 2. Native <template>.content moved into detached element via ownerDocument. */
        "const r=document.createElement('template');"
        "r.innerHTML='<!><h4 data-a=\"1\"></h4><!><!>';"
        "const e=r.content.ownerDocument.createElement('x-frag');"
        "e.appendChild(r.content);"
        "const firstChildGet=Object.getOwnPropertyDescriptor(Node.prototype,'firstChild').get;"
        "const nextSiblingGet=Object.getOwnPropertyDescriptor(Node.prototype,'nextSibling').get;"
        "const prevSiblingGet=Object.getOwnPropertyDescriptor(Node.prototype,'previousSibling').get;"
        "const parentNodeGet=Object.getOwnPropertyDescriptor(Node.prototype,'parentNode').get;"
        "const f0=firstChildGet.call(e);"
        "const f1=nextSiblingGet.call(f0);"
        "out.push([r.content.childNodes.length,e.childNodes.length,"
        "f0&&f0.nodeType,f1&&f1.nodeName,prevSiblingGet.call(f1)===f0,"
        "parentNodeGet.call(f0)===e,f0.isConnected].join(','));"
        /* 3. Drain detached parent into native DocumentFragment using captured Node.prototype.firstChild. */
        "const df=document.createDocumentFragment();"
        "let guard=0,n;"
        "while((n=firstChildGet.call(e))!==null&&++guard<16)df.appendChild(n);"
        "const cl=df.cloneNode(true);"
        "const names=Array.from(cl.childNodes).map(x=>x.nodeName).join(',');"
        "out.push([guard,e.childNodes.length,df.childNodes.length,"
        "df.firstChild.parentNode===df,df.firstChild.nextSibling.nodeName,"
        "names,cl.childNodes[1].getAttribute('data-a')].join(','));"
        "globalThis.pocSummary=out.join('\\n');})()",
        "none,none\n"
        "b\n"
        "0,4,8,H4,true,true,false\n"
        "4,0,4,true,H4,#comment,H4,#comment,#comment,1"));
    /* 4. An element of a document with no native backing (the template
       contents owner, createDocument(), an XML DOMParser document) stays
       the one object for its node once inserted: its children's parent,
       closest(), getElementById(), the body's children and the event path
       all answer it, its classList works, and a listener added on it hears
       its child's click. So does a script-side text node. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const X='http://www.w3.org/1999/xhtml',out=[],b=document.body;"
        "const docs=[document.createElement('template').content.ownerDocument,"
        "document.implementation.createDocument(X,'html',null),"
        "new DOMParser().parseFromString('<r xmlns=\"'+X+'\"/>','application/xml')];"
        "for(let i=0;i<docs.length;i++){const d=docs[i],e=d.createElementNS(X,'div'),"
        "inner=d.createElementNS(X,'section'),a=document.createElement('span'),"
        "t=d.createTextNode('t'+i);e.id='ident'+i;inner.appendChild(a);"
        "e.appendChild(inner);const was=e.__handle===undefined&&"
        "inner.__handle===undefined;"
        "if(i===1)b.insertBefore(e,b.firstChild);else b.appendChild(e);"
        "b.appendChild(t);let heard=0;e.addEventListener('click',()=>heard++);"
        "a.click();e.classList.add('k'+i);"
        "out.push([was,a.parentNode===inner,inner.parentNode===e,"
        "a.closest('div')===e,document.getElementById(e.id)===e,"
        "(i===1?b.firstChild:b.lastChild.previousSibling)===e,"
        "b.lastChild===t,t.previousSibling===e||i===1,e.firstChild===inner,"
        "heard,e.getAttribute('class')].join(','))}"
        "globalThis.pocSummary=out.join('\\n');})()",
        "true,true,true,true,true,true,true,true,true,1,k0\n"
        "true,true,true,true,true,true,true,true,true,1,k1\n"
        "true,true,true,true,true,true,true,true,true,1,k2"));
    /* 4b. Once inserted, a script-side text or comment node's data is the
       native node's: a write reaches the document, a native write is read
       back, and the CharacterData methods edit what the document holds. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const d=document.createElement('template').content.ownerDocument,"
        "h=document.createElement('div'),t=d.createTextNode('old'),"
        "c=d.createComment('note');document.body.appendChild(h);"
        "h.appendChild(t);h.appendChild(c);const out=[];t.data='new';"
        "out.push(h.textContent);t.textContent='native';"
        "out.push(t.data,t.length);t.appendData('!');out.push(h.textContent);"
        "const tail=t.splitText(6);out.push(t.data,tail.data,h.textContent);"
        "c.data='changed';out.push(h.innerHTML.indexOf('<!--changed-->')>=0,"
        "c.cloneNode().data,t.cloneNode().data,"
        "Object.prototype.hasOwnProperty.call(t,'data'));h.remove();"
        "globalThis.pocSummary=out.join(',');})()",
        "new,native,6,native!,native,!,native!,true,changed,native,false"));
    /* 4c. Once inserted, a script-side element answers queries from the
       document's tree, and a deep clone carries template contents. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const X='http://www.w3.org/1999/xhtml',"
        "d=document.createElement('template').content.ownerDocument,"
        "e=d.createElementNS(X,'div'),inner=d.createElementNS(X,'span');"
        "inner.className='in';e.id='queried';e.appendChild(inner);"
        "document.body.appendChild(e);const late=document.createElement('b');"
        "late.className='late';e.appendChild(late);"
        "const t=document.createElement('template');t.innerHTML='<i>x</i>';"
        "e.appendChild(t);const copy=e.cloneNode(true),out=["
        "e.childNodes.length,e.children.length,e.childNodes[1]===late,"
        "e.querySelector('span')===inner,e.querySelector('.late')===late,"
        "e.querySelectorAll('span,b').length,"
        "e.getElementsByTagName('b').length,"
        "document.getElementById('queried').querySelector('.in')===inner,"
        "copy.querySelector('template').content.firstChild.localName];"
        "e.remove();globalThis.pocSummary=out.join(',');})()",
        "3,3,true,true,true,2,1,true,i"));
    /* So do the methods a script-side container defines for itself:
       after insertion append, prepend and replaceChildren are the
       native ones and change the document's tree, for an element of a
       script-side document and one of the template contents owner
       alike. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const X='http://www.w3.org/1999/xhtml',out=[],"
        "docs=[document.implementation.createHTMLDocument(''),new Document(),"
        "document.createElement('template').content.ownerDocument];"
        "for(const d of docs){const e=d.createElementNS(X,'div'),"
        "n=document.createElement('div');"
        "e.appendChild(d.createElementNS(X,'i'));"
        "document.body.appendChild(e);"
        "e.append(document.createElement('b'),'t');"
        "e.prepend(document.createElement('u'));"
        "out.push(e.innerHTML,e.childNodes.length,e.firstChild.localName,"
        "document.body.lastChild===e&&e.querySelector('b')===e.children[2],"
        "e.append===n.append&&e.prepend===n.prepend&&"
        "e.replaceChildren===n.replaceChildren&&"
        "e.appendChild===n.appendChild&&e.dispatchEvent===n.dispatchEvent);"
        "e.replaceChildren(document.createElement('s'));"
        "out.push(e.innerHTML,e.childNodes.length);e.remove();}"
        "globalThis.pocSummary=out.join(',');})()",
        "<u></u><i></i><b></b>t,4,u,true,true,<s></s>,1,"
        "<u></u><i></i><b></b>t,4,u,true,true,<s></s>,1,"
        "<u></u><i></i><b></b>t,4,u,true,true,<s></s>,1"));
    /* 4d. An event on a detached tree stops at the tree's root without
       reading the page's document.body, which a page may redefine; one on
       an attached tree goes on to the document and the window. */
    CHECK(bridge_page_eval(&page,
        "(()=>{const out=[],seen=[],body=document.body;let reads=0;"
        "Object.defineProperty(document,'body',{configurable:true,"
        "get(){reads++;return body}});"
        "const a=document.createElement('div'),"
        "b=a.appendChild(document.createElement('p')),"
        "on=e=>seen.push(e.currentTarget===window?'w':"
        "e.currentTarget===document?'d':e.currentTarget.localName);"
        "[window,document,a,b].forEach(t=>t.addEventListener('poke',on));"
        "b.dispatchEvent(new Event('poke',{bubbles:true}));"
        "out.push(seen.join(''),reads);seen.length=0;"
        "body.appendChild(a);reads=0;"
        "b.dispatchEvent(new Event('poke',{bubbles:true}));"
        "out.push(seen.join(''),reads);"
        "[window,document].forEach(t=>t.removeEventListener('poke',on));"
        "a.remove();delete document.body;"
        "out.push(document.body===body);"
        "globalThis.pocSummary=out.join(',');})()",
        "pdiv,0,pdivdw,0,true"));
    /* 5. CSSOM rule parsing via native __tilefinchCssRuleOpen (comments,
       quoted braces in attribute selectors, UTF-16 emoji, selectorText set). */
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        "const st=document.createElement('style');"
        "st.textContent='/* { */ .a[data-x=\"{\"] /* } */ { color: red; }\\n'"
        "+'.😀 { margin: 1px; }\\n'"
        "+'@media screen { .b { display: block; } }';"
        "document.head.appendChild(st);"
        "const rs=st.sheet.cssRules;"
        "rs[0].selectorText='.a2';"
        "globalThis.pocSummary=[rs.length,rs[0].selectorText,rs[0].style.color,"
        "rs[1].selectorText,rs[2].cssRules[0].selectorText,"
        "typeof globalThis.__tilefinchCssRuleOpen,"
        "typeof globalThis.__tilefinchCssMotionExtract].join('|');"
        "})()",
        "3|.a2|red|.😀|.b|undefined|undefined"));
    CHECK(bridge_page_close(&page));
    return 0;
}

static int test_css_anchor_positioning(void)
{
    puts("test: CSS Anchor Positioning Level 1 supports, CSSOM, and layout");
    BridgePage page;
    static const char anchor_html[] =
        "<!doctype html><html><head><style>"
        "html, body { margin: 0; padding: 0; }"
        "@position-try --flip-alt { position-area: bottom; }"
        ".probe-ok { color: rgb(1, 2, 3); }"
        "@supports (anchor-name: --a) and (position-anchor: --a) "
        "and (position-area: bottom) and (top: anchor(bottom)) "
        "and (width: anchor-size(width)) and (align-self: anchor-center) {"
        "  .probe-ok { color: rgb(10, 20, 30); }"
        "}"
        "#anc { position: absolute; left: 40px; top: 30px; width: 80px; height: 24px; "
        "       anchor-name: --box; }"
        "#t1 { position: fixed; left: anchor(--box left); top: anchor(--box bottom); "
        "      width: anchor-size(--box width); height: calc(anchor-size(--box height) + 6px); }"
        "#t2 { position: fixed; position-anchor: --box; position-area: bottom; "
        "      width: 20px; height: 10px; }"
        "#t3 { position: fixed; left: anchor(--missing right, 13px); "
        "      top: anchor(--missing bottom, 17px); width: 10px; height: 10px; }"
        "#t4 { position: fixed; position-anchor: --missing; position-visibility: anchors-valid; "
        "      left: 50px; top: 50px; width: 12px; height: 12px; }"
        "#scope { anchor-scope: --scoped; position: relative; }"
        "#outer-s { position: absolute; left: 10px; top: 10px; width: 20px; height: 20px; "
        "           anchor-name: --scoped; }"
        "#inner-t { position: fixed; left: anchor(--scoped right, 99px); top: 0; "
        "           width: 10px; height: 10px; }"
        "#flip-anc { position: absolute; left: 10px; top: 2px; width: 30px; height: 20px; "
        "            anchor-name: --top-edge; }"
        "#flip-box { position: fixed; position-anchor: --top-edge; position-area: top; "
        "            position-try-fallbacks: flip-block; width: 30px; height: 20px; }"
        "#pop-btn { position: absolute; left: 120px; top: 50px; width: 40px; height: 18px; }"
        "#pop-el { position: fixed; top: anchor(bottom); left: anchor(left); "
        "          width: 20px; height: 10px; margin: 0; padding: 0; border: 0; }"
        "</style></head><body>"
        "<div id=ok class=probe-ok></div>"
        "<div id=anc></div><div id=t1></div><div id=t2></div>"
        "<div id=t3></div><div id=t4></div>"
        "<div id=outer-s></div><div id=scope><div id=inner-t></div></div>"
        "<div id=flip-anc></div><div id=flip-box></div>"
        "<button id=pop-btn popovertarget=pop-el>go</button>"
        "<div id=pop-el popover>tip</div>"
        "</body></html>";
    CHECK(bridge_page_open(&page, anchor_html));
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        "const out=[];"
        /* 1. CSS.supports positive and negative checks */
        "const sup=["
        "CSS.supports('anchor-name','--a'),"
        "CSS.supports('anchor-name','foo'),"
        "CSS.supports('anchor-scope','all'),"
        "CSS.supports('position-anchor','--a'),"
        "CSS.supports('position-area','bottom'),"
        "CSS.supports('inset-area','top span-right'),"
        "CSS.supports('position-area','top bottom'),"
        "CSS.supports('position-try-fallbacks','flip-block, --flip-alt'),"
        "CSS.supports('position-try-order','most-height'),"
        "CSS.supports('position-visibility','anchors-valid'),"
        "CSS.supports('top','anchor(bottom)'),"
        "CSS.supports('width','anchor(left)'),"
        "CSS.supports('width','anchor-size(width)'),"
        "CSS.supports('align-self','anchor-center'),"
        "CSS.supports('justify-self','anchor-center')"
        "];"
        "out.push(sup.map(x=>x?'1':'0').join(''));"
        /* 2. @supports + getComputedStyle */
        "const csOk=getComputedStyle(document.getElementById('ok'));"
        "const csAnc=getComputedStyle(document.getElementById('anc'));"
        "const csT2=getComputedStyle(document.getElementById('t2'));"
        "out.push([csOk.color,csAnc.anchorName,csOk.anchorName,"
        "csT2.positionAnchor,csT2.positionArea,csOk.positionVisibility].join('|'));"
        /* 3. Layout geometry checks */
        "const r=(id)=>{const b=document.getElementById(id).getBoundingClientRect();"
        "return [Math.round(b.left),Math.round(b.top),Math.round(b.width),Math.round(b.height)].join(',');};"
        "out.push('t1='+r('t1'));"
        "out.push('t2='+r('t2'));"
        "out.push('t3='+r('t3'));"
        "out.push('t4='+r('t4'));"
        "out.push('sc='+r('inner-t'));"
        "out.push('fb='+r('flip-box'));"
        "document.getElementById('pop-el').showPopover();"
        "out.push('pop='+r('pop-el'));"
        /* 4. Closed shadow root appended directly to documentElement with transform anchor */
        "const host=document.createElement('div');"
        "host.style.cssText='position:fixed;inset:0;visibility:hidden;pointer-events:none';"
        "const sr=host.attachShadow({mode:'closed'});"
        "sr.innerHTML='<style>"
        ".a{position:fixed;top:0;left:0;width:10px;height:10px;transform:translate(17px,19px);anchor-name:--p;}"
        ".b{position:fixed;width:10px;height:10px;position-anchor:--p;position-area:bottom;}"
        "</style><div class=a></div><div class=b></div>';"
        "document.documentElement.append(host);"
        "const ra=sr.querySelector('.a').getBoundingClientRect();"
        "const rb=sr.querySelector('.b').getBoundingClientRect();"
        "host.remove();"
        "out.push('sh='+[Math.round(ra.left),Math.round(ra.top),Math.round(rb.left),Math.round(rb.top)].join(','));"
        "globalThis.pocSummary=out.join('\\n');})()",
        "101111011110111\n"
        "rgb(10, 20, 30)|--box|none|--box|bottom|always\n"
        "t1=40,54,80,30\n"
        "t2=70,54,20,10\n"
        "t3=13,17,10,10\n"
        "t4=50,50,12,12\n"
        "sc=99,0,10,10\n"
        "fb=10,22,30,20\n"
        "pop=120,68,20,10\n"
        "sh=17,19,17,29"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* Anchor-positioning declarations that fail their grammar are dropped in
   rules and style attributes, so an earlier valid one still applies and
   layout and getComputedStyle agree; CSS-wide keywords give the initial
   (or, for inherit, the parent's) value; a var() value is checked once
   substituted. */
static int test_anchor_declaration_validation(void)
{
    puts("test: invalid anchor-positioning declarations are dropped");
    BridgePage page;
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><head><style>body{margin:0}"
        "#a{anchor-name:--a;width:100px;height:20px;margin-left:300px}"
        "#x{anchor-name:--a,;width:40px;height:40px;margin-left:20px}"
        "#b{anchor-name:--b;anchor-name:12px;width:100px;height:20px;"
        "margin-left:150px}"
        "#y{position:absolute;width:10px;height:10px;position-anchor:--a;"
        "position-area:bottom}"
        "#z{position:absolute;width:10px;height:10px;position-anchor:--b;"
        "position-area:bottom}"
        "#v1{--x:12px;anchor-name:var(--x)}"
        "#v2{--y:--c;anchor-name:var(--y)}"
        "#par{anchor-name:--p;position-anchor:--a}"
        "#kid{anchor-name:inherit;position-anchor:inherit}"
        ".pa{position-anchor:--a}#ini{position-anchor:initial}"
        "#uns{position-area:bottom;position-area:unset}"
        "#bad{position-area:top;position-area:top left right}"
        "</style></head><body>"
        "<div id=a>A</div><div id=x>X</div><div id=b>B</div>"
        "<div id=y>Y</div><div id=z>Z</div>"
        "<div id=v1></div><div id=v2></div>"
        "<div id=par><div id=kid></div></div>"
        "<div id=ini class=pa></div><div id=uns></div><div id=bad></div>"
        "<div id=inl style='anchor-name:--q;anchor-name:12px;"
        "position-area:left;position-area:nope'></div>"
        "</body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{const g=id=>getComputedStyle(document.getElementById(id));"
        "const r=id=>{const b=document.getElementById(id)"
        ".getBoundingClientRect();return id+'='+b.left+','+b.top;};"
        "globalThis.pocSummary=[r('y'),r('z'),g('x').anchorName,"
        "g('b').anchorName,g('v1').anchorName,g('v2').anchorName,"
        "g('kid').anchorName+'/'+g('kid').positionAnchor,"
        "g('ini').positionAnchor,g('uns').positionArea,g('bad').positionArea,"
        "g('inl').anchorName+'/'+g('inl').positionArea].join(' ');})()",
        "y=345,20 z=195,80 none --b none --c --p/--a auto none top --q/left"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* position-try is a shorthand for position-try-order and
   position-try-fallbacks: declaration order, specificity and !important
   decide between it and its longhands, in rules and in style attributes;
   var() splits once substituted, CSS-wide keywords set both, an invalid
   value is dropped. A longhand whose var() gives a shorthand value is
   invalid, and so is a shorthand whose var() gives only an order; no
   leading byte of a longhand's value makes it read as a shorthand. Each
   .p box overflows to the right of #a unless a
   flip-inline fallback moves it left (left 800 rather than 940). */
static int test_position_try_shorthand(void)
{
    puts("test: position-try expands into its longhands");
    BridgePage page;
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><head><style>body{margin:0}"
        "#a{anchor-name:--a;width:40px;height:20px;margin-left:900px}"
        ".p{position:absolute;width:100px;height:10px;position-anchor:--a;"
        "position-area:right}"
        "#s1{position-try:flip-inline}"
        "#s2{position-try-fallbacks:flip-inline;position-try:none}"
        "#s3{position-try:none;position-try-fallbacks:flip-inline}"
        ".s4{position-try:flip-inline!important}"
        "#s4{position-try-fallbacks:none}"
        "#s5{position-try:most-height flip-inline, --t}"
        "#s6{--f:most-width flip-inline;position-try:var(--f)}"
        "#par{position-try:most-height flip-inline}"
        "#s7{position-try:inherit}"
        "#s8{position-try-fallbacks:flip-inline;position-try:bogus value}"
        "#s9{position-try-fallbacks:flip-inline;position-try:initial}"
        "#s10{--g:bogus;position-try-order:most-width;"
        "position-try:var(--g)}"
        "#s11{--h:most-width flip-inline;position-try-fallbacks:var(--h)}"
        "#s12{--h:most-width flip-inline;position-try-order:var(--h);"
        "position-try-fallbacks:flip-inline}"
        "#s13{--k:most-width;position-try-fallbacks:flip-inline;"
        "position-try:var(--k)}"
        "#s14{--h:most-width flip-inline;position-try-fallbacks:!var(--h)}"
        "#s15{--h:most-width flip-inline;"
        "position-try-fallbacks:\001var(--h)}"
        "</style></head><body><div id=a>A</div>"
        "<div id=s1 class=p></div><div id=s2 class=p></div>"
        "<div id=s3 class=p></div><div id=s4 class='p s4'></div>"
        "<div id=s5 class=p></div><div id=s6 class=p></div>"
        "<div id=par><div id=s7 class=p></div></div>"
        "<div id=s8 class=p></div><div id=s9 class=p></div>"
        "<div id=s10 class=p></div><div id=s11 class=p></div>"
        "<div id=s12 class=p></div><div id=s13 class=p></div>"
        "<div id=s14 class=p></div><div id=s15 class=p></div>"
        "<div id=i1 class=p style='position-try-fallbacks:flip-inline;"
        "position-try:none'></div>"
        "<div id=i2 class=p style='position-try:none;"
        "position-try-fallbacks:flip-inline'></div>"
        "<div id=i3 class=p style='position-try:most-height flip-inline;"
        "position-try-order:normal'></div>"
        "<div id=i4 class=p style='--h:most-width flip-inline;"
        "position-try-fallbacks:var(--h)'></div>"
        "<div id=i5 class=p style='--k:most-width;"
        "position-try-fallbacks:flip-inline;position-try:var(--k)'></div>"
        "<div id=i6 class=p style='--f:most-width flip-inline;"
        "position-try:var(--f)'></div>"
        "</body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{const e=id=>document.getElementById(id);"
        "globalThis.pocSummary=['s1','s2','s3','s4','s5','s6','s7','s8',"
        "'s9','s10','s11','s12','s13','s14','s15','i1','i2','i3','i4','i5',"
        "'i6'].map(id=>{const s=getComputedStyle(e(id));"
        "return id+'='+e(id).getBoundingClientRect().left+'['+s.positionTry"
        "+'|'+s.positionTryOrder+'|'+s.positionTryFallbacks+']';})"
        ".join(' ');})()",
        "s1=800[flip-inline|normal|flip-inline] s2=940[none|normal|none] "
        "s3=800[flip-inline|normal|flip-inline] "
        "s4=800[flip-inline|normal|flip-inline] "
        "s5=800[most-height flip-inline, --t|most-height|flip-inline, --t] "
        "s6=800[most-width flip-inline|most-width|flip-inline] "
        "s7=800[most-height flip-inline|most-height|flip-inline] "
        "s8=800[flip-inline|normal|flip-inline] s9=940[none|normal|none] "
        "s10=940[none|normal|none] s11=940[none|normal|none] "
        "s12=800[flip-inline|normal|flip-inline] s13=940[none|normal|none] "
        "s14=940[none|normal|none] s15=940[none|normal|none] "
        "i1=940[none|normal|none] "
        "i2=800[flip-inline|normal|flip-inline] "
        "i3=800[flip-inline|normal|flip-inline] i4=940[none|normal|none] "
        "i5=940[none|normal|none] "
        "i6=800[most-width flip-inline|most-width|flip-inline]"));
    CHECK(bridge_page_close(&page));
    return 0;
}

/* The HTML UA sheet hides input[type=hidden] with !important, so author
   display rules (even !important ones) leave it display:none and boxless,
   while <template>'s display:none is an ordinary UA default that author
   CSS overrides. Computed style and layout must agree in both cases. */
static int test_hidden_input_and_template_author_display(void)
{
    puts("test: author display on <input type=hidden> and <template>");
    BridgePage page;
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><head><style>body{margin:0}"
        "input{display:inline-block;width:100px;height:30px;"
        "border:2px solid red}"
        "template{display:block;height:40px;background:red}"
        ".t{display:block !important}</style></head><body>"
        "<div id=d1><input id=h type=hidden value=x></div>"
        "<div id=d2><input id=h2 class=t type=hidden value=y></div>"
        "<template id=tp><p>t</p></template>"
        "<p id=after>after</p></body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{const g=id=>document.getElementById(id);"
        "const r=id=>g(id).getBoundingClientRect().height;"
        "globalThis.pocSummary=[getComputedStyle(g('h')).display,r('h'),"
        "r('d1'),getComputedStyle(g('h2')).display,r('d2'),"
        "getComputedStyle(g('tp')).display,r('tp'),"
        "g('after').getBoundingClientRect().top].join();})()",
        "none,0,0,none,0,block,40,56"));
    CHECK(bridge_page_close(&page));
    return 0;
}

static int test_anchor_probe_after_body(void)
{
    puts("test: anchor support probe appended after a non-empty body");
    /* The feature probe chatgpt.com runs before choosing a polyfill: a
       fixed host that paints nothing, appended to <html> after a body
       with content, so its static position is not its inset position. */
    BridgePage page;
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><body><p>x</p>"
        "<div style='height:300px'></div></body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        "const host=document.createElement('div');"
        "host.style.cssText='all:initial;position:fixed;inset:0;"
        "visibility:hidden;pointer-events:none';"
        "const root=host.attachShadow({mode:'closed'});"
        "const make=(css)=>{const e=document.createElement('div');"
        "e.style.cssText=css;root.append(e);return e;};"
        "const n=make('position:absolute;left:23px;top:31px;width:10px;"
        "height:10px;anchor-name:--absolute');"
        "const r=make('position:fixed;left:anchor(--absolute left);"
        "top:anchor(--absolute bottom);width:10px;height:10px');"
        "const i=make('width:10px;height:10px;anchor-name:--probe;"
        "transform:translate(17px,19px)');"
        "const s=make('position:fixed;position-anchor:--probe;"
        "position-area:bottom;width:10px;height:10px');"
        "document.documentElement.append(host);"
        "const f=(e)=>{const b=e.getBoundingClientRect();"
        "return Math.round(b.left)+','+Math.round(b.top);};"
        "globalThis.pocSummary=[f(n),f(r),f(i),f(s)].join(' ');"
        "host.remove();})()",
        "23,31 23,41 17,19 17,29"));
    CHECK(bridge_page_close(&page));
    return 0;
}

static int test_empty_fixed_box_geometry(void)
{
    puts("test: fixed boxes that paint nothing stay on the viewport");
    /* A viewport-fixed box with no paint has no fixed range of its own.
       a: alone. b, c: just before and just after a painted fixed sibling
       (p), whose range starts or ends at their command index; e: an empty
       static box between b and p, so also at that index. n: nested in
       a painted fixed parent (q); qa: an empty absolute child of q, at the
       index where the next painted fixed sibling (r) starts. h: an empty
       fixed host with positioned and static children. z: from the
       bottom. The painted <i> rules keep a, h and z off any fixed range's
       edge. Each is read at scroll 0 and scrolled, and hit at its
       centre (e lies below the viewport until scrolled). */
    BridgePage page;
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><head><style>body{margin:0}"
        ".sp{height:600px}"
        "#a{position:fixed;top:100px;left:10px;width:40px;height:20px}"
        "#b{position:fixed;top:30px;left:60px;width:40px;height:20px}"
        "#p{position:fixed;top:200px;left:110px;width:40px;height:20px;"
        "background:#f00}"
        "#c{position:fixed;top:50px;left:160px;width:40px;height:20px}"
        "#e{width:30px;height:10px}"
        "#q{position:fixed;top:120px;left:0;width:100px;height:60px;"
        "border:3px solid #00f;background:#0f0}"
        "#n{position:fixed;top:10px;left:420px;width:20px;height:20px}"
        "#qa{position:absolute;top:5px;left:5px;width:20px;height:20px}"
        "#r{position:fixed;top:240px;left:300px;width:30px;height:10px;"
        "background:#f0f}"
        "#h{position:fixed;top:60px;left:220px;width:60px;height:50px}"
        "#ha{position:absolute;top:7px;left:3px;width:10px;height:10px}"
        "#hs{width:10px;height:10px}"
        "#z{position:fixed;bottom:30px;left:330px;width:40px;height:20px}"
        "i{display:block;height:1px;background:#888}"
        "</style></head><body><div class=sp></div>"
        "<i></i><div id=a></div><i></i>"
        "<div id=b></div><div id=e></div><div id=p></div><div id=c></div><i></i>"
        "<div id=q><div id=n></div><div id=qa></div></div><div id=r></div>"
        "<i></i><div id=h><div id=hs></div><div id=ha></div></div><i></i>"
        "<div id=z></div><i></i>"
        "<div class=sp></div></body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        "const ids=['a','b','c','e','n','qa','h','hs','ha','z'];"
        "const read=()=>ids.map((id)=>{"
        "const e=document.getElementById(id),b=e.getBoundingClientRect();"
        "const x=Math.round(b.left+b.width/2),y=Math.round(b.top+b.height/2);"
        "const hit=document.elementFromPoint(x,y);"
        "return id+'='+Math.round(b.left)+','+Math.round(b.top)"
        "+(hit===e?'':'!'+(hit&&hit.id));}).join(' ');"
        "const z=()=>innerHeight-50;"
        "const out=['vh-50='+z(),read(),'o='+document.getElementById('a')"
        ".offsetTop+','+document.getElementById('h').offsetLeft];"
        "scrollTo(0,300);"
        "out.push('y='+scrollY,read(),'o='+document.getElementById('a')"
        ".offsetTop+','+document.getElementById('h').offsetLeft);"
        "globalThis.pocSummary=out.join('\\n');})()",
        "vh-50=506\n"
        "a=10,100 b=60,30 c=160,50 e=0,602!null n=420,10 qa=8,128 "
        "h=220,60 hs=220,60 ha=223,67 z=330,506\n"
        "o=100,220\n"
        "y=300\n"
        "a=10,100 b=60,30 c=160,50 e=0,302 n=420,10 qa=8,128 "
        "h=220,60 hs=220,60 ha=223,67 z=330,506\n"
        "o=100,220"));
    CHECK(bridge_page_close(&page));
    /* The chatgpt.com anchor probe (test_anchor_probe_after_body) run
       on a scrolled page: its host and the boxes inside it are fixed. */
    CHECK(bridge_page_open(&page,
        "<!doctype html><html><body><p>x</p>"
        "<div style='height:2000px'></div></body></html>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        "scrollTo(0,300);"
        "const host=document.createElement('div');"
        "host.style.cssText='all:initial;position:fixed;inset:0;"
        "visibility:hidden;pointer-events:none';"
        "const root=host.attachShadow({mode:'closed'});"
        "const make=(css)=>{const e=document.createElement('div');"
        "e.style.cssText=css;root.append(e);return e;};"
        "const n=make('position:absolute;left:23px;top:31px;width:10px;"
        "height:10px;anchor-name:--absolute');"
        "const r=make('position:fixed;left:anchor(--absolute left);"
        "top:anchor(--absolute bottom);width:10px;height:10px');"
        "const i=make('width:10px;height:10px;anchor-name:--probe;"
        "transform:translate(17px,19px)');"
        "const s=make('position:fixed;position-anchor:--probe;"
        "position-area:bottom;width:10px;height:10px');"
        "document.documentElement.append(host);"
        "const f=(e)=>{const b=e.getBoundingClientRect();"
        "return Math.round(b.left)+','+Math.round(b.top);};"
        "globalThis.pocSummary=[scrollY,f(host),f(n),f(r),f(i),f(s)]"
        ".join(' ');host.remove();})()",
        "300 0,0 23,31 23,41 17,19 17,29"));
    CHECK(bridge_page_close(&page));
    return 0;
}

static int test_quickjs_closure_hash_and_line_col(void)
{
    puts("test: QuickJS closure hash (>32 vars + with) and SWAR line/col");
    BridgePage page;
    CHECK(bridge_page_open(&page, "<!doctype html><body></body>"));
    CHECK(bridge_page_eval(&page,
        "(()=>{"
        /* 1. >40 captured closure vars in direct eval + inner closures */
        "let decl='', sum='';"
        "for(let i=0;i<48;i++){decl+='let v'+i+'='+i+';';sum+=(i?'+':'')+'v'+i;}"
        "const fn=eval('(function(){'+decl+'return ()=>{return ('+sum+');};})()');"
        "const r1=fn();"
        /* 2. Dynamic scope (with) alongside >40 closure vars must still resolve */
        "const fn2=eval('(function(){'+decl+'const obj={v5:500,dyn:7};"
        "with(obj){return ()=>v0+v5+v47+dyn;}})()');"
        "const r2=fn2();"
        /* 3. Long single-line ASCII (>256 chars) + multiline + UTF-8 stack line/col */
        "const pad=' '.repeat(260);"
        "let line1=0, line3=0;"
        "try{eval(pad+'throw new Error(\"e1\")');}catch(e){"
        "const m=/:(\\d+):(\\d+)/.exec(e.stack||'');line1=m?(m[1]+':'+m[2]):'none';}"
        "try{eval('const a=\"😀é\";\\n'+pad+'\\nthrow new Error(\"e3\")');}catch(e){"
        "const m=/:(\\d+):(\\d+)/.exec(e.stack||'');line3=m?(m[1]+':'+m[2]):'none';}"
        "globalThis.pocSummary=[r1,r2,line1,line3].join('|');"
        "})()",
        "1128|554|1:276|3:16"));
    CHECK(bridge_page_close(&page));
    return 0;
}

int main(void)
{
    CHECK(test_offset_geometry_semantics() == 0);
    CHECK(test_tree_walker_semantics() == 0);
    CHECK(test_query_all_builds_list_natively() == 0);
    CHECK(test_bounding_rect_builds_no_geometry_object() == 0);
    CHECK(test_query_steps_over_shadow_trees() == 0);
    CHECK(test_new_nodes_skip_full_slot_search() == 0);
    CHECK(test_removed_head_outlives_parse() == 0);
    CHECK(test_query_all_list_semantics() == 0);
    CHECK(test_stream_dom_fast_paths() == 0);
    CHECK(test_auto_direction_follows_text() == 0);
    CHECK(test_form_style_reach() == 0);
    CHECK(test_shadow_roots_count_when_connected() == 0);
    CHECK(test_computed_style_variables_follow_changes() == 0);
    CHECK(test_detached_native_interop_and_template_display() == 0);
    CHECK(test_fragment_insertion_loads_frames() == 0);
    CHECK(test_css_anchor_positioning() == 0);
    CHECK(test_anchor_declaration_validation() == 0);
    CHECK(test_position_try_shorthand() == 0);
    CHECK(test_hidden_input_and_template_author_display() == 0);
    CHECK(test_anchor_probe_after_body() == 0);
    CHECK(test_empty_fixed_box_geometry() == 0);
    CHECK(test_quickjs_closure_hash_and_line_col() == 0);
    puts("tilefinch-dom-bridge-call-tests: all checks passed");
    return 0;
}
