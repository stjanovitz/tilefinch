"""Web form, history and database state transitions through the host browser."""
import json
import re
import unittest

from test_interactive_until import InteractiveUntilTest

# Import only the test helper; don't run the interactive tooling suite twice.
run_lab = InteractiveUntilTest.run_lab
del InteractiveUntilTest


class WebStateTest(unittest.TestCase):
    run_lab = run_lab

    def probe(self, script, body="", until="", commands=""):
        if until:
            commands += f"until 100 16 {until}\n"
        statement = " ".join(script.strip().splitlines())
        result = self.run_lab(
            commands + f"js JSON.stringify({statement})\nquit\n",
            ("--psp-profile", "realistic"),
            "<!doctype html><meta charset=utf-8>" + body,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        output = re.findall(r'^loop-js ok=yes value="(.*)" error=""$', result.stdout, re.M)
        self.assertNotIn("loop-js ok=no", result.stdout)
        self.assertTrue(output, result.stdout)
        self.assertIn("interactive teardown=0", result.stdout)
        return json.loads(output[-1])



    def test_dialog_nested_close_does_not_restart_toggle(self):
        self.assertEqual(self.probe("""(() => {
            a.focus(); d.showModal(); let count=0;
            d.addEventListener("beforetoggle", e=>{
                if(e.newState==="closed" && ++count===1) d.close("nested");
            });
            d.close("outer");
            const first=[count,d.returnValue,document.activeElement.id];
            d.showModal(); d.close("again");
            return [...first,count,d.returnValue,document.activeElement.id];
        })()""", '<input id=a><dialog id=d><input></dialog>'),
            [1, "outer", "a", 2, "again", "a"])

    def test_custom_event_misses_do_not_retain_arbitrary_names(self):
        def growth(name):
            return self.probe("""(() => {
                const send=t=>h.dispatchEvent(new Event(t,{bubbles:true}));
                send("row:0");
                const start=performance.memory.usedJSHeapSize;
                for(let i=0;i<512;i++) send("row:"+%s);
                const bytes=performance.memory.usedJSHeapSize-start;
                h.setAttribute("onrow:0","this.id='called'");
                send("row:0");
                return [bytes,document.querySelector('div').id];
            })()""" % name, '<div id=h></div>')
        repeated, _ = growth("0")
        unique, called = growth("i")
        self.assertLess(unique, repeated + 16384)
        self.assertEqual(called, "called")

    def test_transition_probe_is_not_a_css_property(self):
        self.assertEqual(self.probe("""(() => {
            h.style.transition="opacity 1s";
            return [h.style.getPropertyValue(":transition-hint"),h.style.transition];
        })()""", '<div id=h></div>'), ["", "opacity 1s"])

    def test_focus_rechecks_target_after_blur(self):
        page = '<input id=a><input id=b><dialog><input id=c></dialog>'
        for handler, expected in [
                ("a.focus()", "a"),
                ("b.remove()", ""),
                ("document.querySelector('dialog').showModal()", "c")]:
            with self.subTest(handler=handler):
                self.assertEqual(self.probe("""(() => {
                    const [a,b]=document.querySelectorAll('input');
                    a.focus(); a.onblur=()=>{%s}; b.focus();
                    return [document.activeElement.id,
                      [...document.querySelectorAll(':focus')].map(e=>e.id)];
                })()""" % handler, page), [expected, [expected] if expected else []])

    def test_dialog_releases_focus_on_close(self):
        page = '<input id=a><dialog><input id=b></dialog>'
        for opening, closing, expected in [
                ("d.showModal()", "d.close()", ""),
                ("a.focus();d.show()", "d.close()", "a"),
                ("a.focus();d.showModal();a.remove()", "d.close()", ""),
                ("d.showModal()", "d.open=false;a.focus()", "a"),
                ("d.showModal()", "d.removeAttribute('open');a.focus()", "a")]:
            with self.subTest(opening=opening, closing=closing):
                self.assertEqual(self.probe("""(() => {
                    const a=document.querySelector('input'),d=document.querySelector('dialog');
                    %s; const during=document.activeElement.id; %s;
                    return [during,document.activeElement.id,!!d.querySelector(':focus')];
                })()""" % (opening, closing), page), ["b", expected, False])

    def test_focus_options_can_disable_target(self):
        self.assertEqual(self.probe("""(() => {
            a.focus();
            b.focus({get preventScroll(){b.disabled=true; return true}});
            return [document.activeElement.id,
              [...document.querySelectorAll(':focus')].map(el=>el.id)];
        })()""", '<input id=a><input id=b>'), ["a", ["a"]])

    def test_dialog_restores_focus_from_shadow_input(self):
        self.assertEqual(self.probe("""(() => {
            const a=document.querySelector('input'),d=document.querySelector('dialog'),
              root=d.firstChild.attachShadow({mode:'closed'});
            root.innerHTML='<input id=inner>';
            a.focus(); d.showModal(); root.firstChild.focus();
            const during=root.activeElement.id;
            d.close();
            return [during,document.activeElement.id,root.activeElement===null];
        })()""", '<input id=a><dialog><div></div></dialog>'), ["inner","a",True])

    def test_focus_mark_clears_when_target_becomes_unavailable(self):
        for lose, restore in [('a.remove()', 'document.body.append(saved)'),
                              ('a.disabled=true', 'a.disabled=false')]:
            with self.subTest(lose=lose):
                self.assertEqual(self.probe("""(() => {
                    b.focus(); %s;
                    return [document.activeElement.id,
                      [...document.querySelectorAll(':focus')].map(el=>el.id)];
                })()""" % restore, '<input id=a><input id=b>',
                    commands='js (globalThis.saved=a,a.focus(),%s)\ntick 8 16\n' % lose),
                    ["b",["b"]])

    def test_edit_preserves_rich_text_boundaries(self):
        self.assertEqual(self.probe("document.getElementById('t').innerHTML",
            '<div id=t contenteditable><p>A</p><p>B<br><b>C</b></p></div>',
            commands='focus-id t\ntype !\nbackspace\ntype X\n'),
            '<p>A</p><p>B<br><b>CX</b></p>')

    def test_empty_rich_editor_keeps_placeholder_structure(self):
        self.assertEqual(self.probe("document.getElementById('t').innerHTML",
            '<div id=t contenteditable><p><br></p></div>',
            commands='focus-id t\ntype Hello\n'), '<p>Hello<br></p>')

    def test_select_label_matches_submission(self):
        for attrs in [('disabled', ''), ('selected', 'selected')]:
            page = ('<form><select name=q><option %s>Apples</option>'
                    '<option %s>Bananas</option></select></form>' % attrs)
            result = self.run_lab('find Bananas\nfind Apples\nquit\n', (), page)
            self.assertEqual(re.findall(r'loop-find .*?matches=(\d+)', result.stdout),
                             ['1', '0'], result.stdout[-900:])
            self.assertEqual(self.probe("new FormData(document.forms[0]).get('q')",
                                       page), "Bananas")

    def test_select_size_matches_paint_and_reset(self):
        for size, index in (("2px", -1), ("1.5", 1), (" +02", -1), ("-2", 1)):
            with self.subTest(size=size):
                page = (f'<form><select size="{size}" name=q>'
                        '<optgroup disabled><option>Pears</option></optgroup>'
                        '<option>Apples</option></select></form>')
                display = self.run_lab('find Apples\nquit\n', (), page)
                self.assertIn(f'matches={int(index == 1)} ', display.stdout)
                self.assertEqual(self.probe("""(()=>{
                  const f=document.forms[0],s=f.elements.q;
                  const read=()=>[s.selectedIndex,new FormData(f).get('q')];
                  const before=read(); s.selectedIndex=0; f.reset();
                  return [before,read()]})()""", page),
                  [[index, "Apples" if index == 1 else None]] * 2)

    def test_radio_batch_invalidation(self):
        self.assertEqual(self.probe("""
          (()=>{const f=document.forms[0], a=f.elements[0], b=f.elements[1];
            let seen=0;
            a.oninvalid=()=>{b.name='new';b.required=true};
            b.oninvalid=()=>seen++;
            const valid=f.checkValidity();
            b.name=a.name; a.defaultChecked=true; b.checked=true; f.reset();
            return [valid,seen,a.checked,b.checked];})()
        """, '<form><input required type=radio name=r><input type=radio name=r></form>'),
            [False, 1, True, False])

    def test_live_form_collections_and_reserved_names(self):
        self.assertEqual(self.probe("""
          (()=>{const f=document.forms[0], list=f.elements, g=list.namedItem('q');
            const item=list.namedItem('item'), named=list.namedItem('namedItem');
            f.firstChild.remove();
            return [list===f.elements,list.length,g.length,g.item(0)===list[0],
                    item===list.item(1),named===list[2]];})()
        """, '<form><input name=q><input name=q><input name=item><input name=namedItem></form>'),
            [True, 3, 1, True, True, True])

    def test_select_explicit_empty(self):
        self.assertEqual(self.probe("""
          (()=>{const s=document.querySelector('select'); s.selectedIndex=-1;
            return [s.selectedIndex,s.value,new FormData(s.form).has('q'),
                    s.options.namedItem('')===null,s.options.b===s.options[1]];})()
        """, '<form><select name=q><option selected>A</option><option id=b selected>B</option></select></form>'),
            [-1, '', False, True, True])

    def test_options_sparse_write_is_bounded(self):
        self.assertEqual(self.probe("""
          (()=>{const s=document.querySelector('select'), o=new Option('B');
            s.options[100002]=o;
            return [o.parentNode===null,s.length,s.value];})()
        """, '<select><option>A</option></select>'), [True,1,'A'])

    def test_navigation_native_back_and_forward(self):
        self.assertEqual(self.probe("""
          [out,n.currentEntry===two,n.canGoForward,n.canGoBack,
           n.currentEntry.getState(),history.state,n.entries().length]
        """, """<script>
          history.replaceState('one','','/same'); history.pushState('two','','/same');
          var n=navigation, two=n.currentEntry, out=[];
          n.updateCurrentEntry({state:2}); history.pushState('three','','/same');
          n.oncurrententrychange=e=>out.push(e.navigationType+e.from.index);
          onpopstate=e=>out.push(e.state);
        </script>""",commands='back\nback\nforward\n'),
          [['traverse2','two','traverse1','one','traverse0','two'],True,True,True,2,'two',3])

    def test_navigation_commit_and_intercept(self):
        self.assertEqual(self.probe("[out,location.pathname,n.entries().length]", """
          <script>
          var n=navigation, out=[], start=n.currentEntry, s={page:1};
          n.onnavigate=e=>{
            out.push(e instanceof NavigateEvent,e.canIntercept,e.info,e.destination.getState().page);
            e.intercept({handler:async()=>{out.push('handler');await 0;out.push('done')}});
          };
          n.oncurrententrychange=e=>out.push(e.from===start,e.navigationType);
          n.onnavigatesuccess=()=>out.push('success');
          var r=n.navigate('/article',{state:s,info:'go'}); s.page++;
          r.committed.then(v=>out.push(v===n.currentEntry));
          r.finished.then(v=>{v.getState().page=3;out.push(v.getState().page)});
          </script>""",commands='tick 4 16\n'),
          [[True,True,'go',1,True,'push','handler','done',True,'success',1],'/article',2])

    def test_navigation_dispose_and_bounded_history(self):
        self.assertEqual(self.probe("[out,history.length,n.entries().length]", """
          <script>
          var n=navigation,out=[],start=n.currentEntry;
          start.ondispose=()=>out.push(start.index);
          setTimeout(async()=>{
            for(let i=0;i<65;i++)history.pushState(i,'','#same');
            const a=n.entries(),old=n.currentEntry;
            out.push(a.length,a[0].index,old.index,old.id!==a[0].id);
            await n.traverseTo(a[0].key).finished;
            out.push(history.state,n.canGoBack);
            history.pushState(66,'','#fork');out.push(old.index,n.canGoForward);
            const bad=n.traverseTo(old.key);
            bad.committed.catch(e=>out.push(e.name));bad.finished.catch(e=>out.push(e.name));
          },0);
          </script>""",commands='tick 12 16\n'),
          [[-1,64,0,63,True,1,False,-1,False,'InvalidStateError','InvalidStateError'],2,2])

    def test_navigation_cancellation_and_error(self):
        self.assertEqual(self.probe("[out,history.length,location.hash]", """
          <script>var n=navigation,out=[];
          n.addEventListener('navigate',e=>e.preventDefault(),{once:true});
          const r=n.navigate('#cancel');
          r.committed.catch(e=>out.push(e.name)); r.finished.catch(e=>out.push(e.name));
          n.onnavigate=e=>e.intercept({handler(){throw Error('failed')}});
          n.onnavigateerror=e=>out.push(e.error.message);
          const next=n.navigate('#ok');
          next.committed.then(v=>out.push(v===n.currentEntry));
          next.finished.catch(e=>out.push(e.message));
          </script>""",commands='tick 5 16\n'),
          [['AbortError','AbortError',True,'failed','failed'],2,'#ok'])

    def test_navigation_intercept_real_link(self):
        self.assertEqual(self.probe("[out,location.pathname,n.entries().length]", """
          <a id=route href="/route"><span>Next</span></a>
          <script>var n=navigation,out=[];
          n.onnavigate=e=>{
            out.push(e.sourceElement?.id,e.userInitiated,e.navigationType);
            e.intercept({handler:()=>out.push(location.pathname)});
          };
          </script>""",commands='focus-id route\ncross\ntick 3 16\n'),
          [['route',True,'push','/route'],'/route',2])

    def test_navigation_fragments_replace_and_reload(self):
        self.assertEqual(self.probe("[out,location.hash,history.length]", """
          <script>var n=navigation,out=[];
          onhashchange=()=>out.push(location.hash);
          n.onnavigate=e=>{
            if(e.navigationType==='reload')e.intercept();
          };
          (async()=>{
            let old=await n.navigate('#one',{state:1}).finished;
            let now=await n.navigate('#two',{history:'replace',state:2}).finished;
            out.push(old.key===now.key,old.id!==now.id,old.index,now.index);
            let reloaded=await n.reload().finished;
            out.push(reloaded===now,reloaded.getState());
            await n.back().finished;
            await n.forward().finished;
            out.push(n.currentEntry===now);
          })();
          </script>""",commands='tick 10 16\n'),
          [[True,True,-1,1,True,2,'#two','#two','','#two',True],'#two',2])

    def test_navigation_fragment_state_inheritance(self):
        self.assertEqual(self.probe("[out,location.hash,n.entries().length]", """
          <a id=jump href="#first">Jump</a>
          <script>var n=navigation,out=[];
          n.updateCurrentEntry({state:'hello'});
          n.onnavigate=e=>out.push(e.hashChange,e.destination.getState());
          n.oncurrententrychange=()=>out.push(n.currentEntry.getState());
          </script>""",commands='focus-id jump\ncross\nback\nforward\n'),
          [[True,'hello','hello']*3,'#first',2])

    def test_navigation_forbidden_history_has_no_event(self):
        self.assertEqual(self.probe("""(()=>{
          const n=navigation,out=[];
          n.onnavigate=e=>{out.push(e.type);e.preventDefault()};
          try{history.pushState(1,'','https://different.example/test')}
          catch(e){out.push(e.name)}
          return [out,history.length];})()"""),[['SecurityError'],1])

    def test_navigation_superseded_and_detached(self):
        self.assertEqual(self.probe("[out,location.hash,history.length]", """
          <script>var n=navigation,out=[],resolveOld,signal;
          n.addEventListener('navigate',e=>{
            signal=e.signal;
            e.intercept({handler:()=>new Promise(resolve=>resolveOld=resolve)});
          },{once:true});
          let old=n.navigate('/one');
          old.finished.catch(e=>out.push(e.name));
          n.onnavigatesuccess=()=>out.push('ok');
          n.navigate('#two');
          out.push(signal.aborted);resolveOld();
          </script>""",commands='tick 4 16\n'),
          [['ok',True,'AbortError'],'#two',3])

    def test_native_back_distinguishes_identical_script_urls(self):
        self.assertEqual(self.probe("""
          [events, history.state,location.pathname,changes]
        """, """<script>
          var events=[],changes=0;
          history.replaceState('one','','/one');
          history.pushState('two','','/two');
          history.pushState('three','','/two');
          addEventListener('popstate',e=>events.push(e.state));
          addEventListener('hashchange',()=>changes++);
        </script>""",commands='back\nback\nforward\n'),
          [['two','one','two'],'two','/two',0])

    def test_history_traversal_and_pruning(self):
        self.assertEqual(self.probe("""
          [events, history.state,location.pathname,history.length,changes]
        """, """<script>
          var events=[],changes=0;
          history.replaceState('initial','','/one');
          history.pushState('two','','/two');
          history.pushState('three','','/two#x');
          addEventListener('hashchange',()=>changes++);
          addEventListener('popstate',e=>{
            events.push(e.state);
            if(events.length===1) history.forward();
            else if(events.length===2) history.go(-2);
            else history.pushState('last','','/last');
          });
          history.back();
        </script>""",commands='tick 8 16\n'),
          [['two','three','initial'],'last','/last',2,3])

    def test_history_deep_traversal_and_branch(self):
        self.assertEqual(self.probe("[out,history.state,history.length]", """
          <script>var out=[];
          addEventListener('popstate', e=>{
            out.push(e.state);
            if(out.length===1)history.go(63);
            if(out.length===2)history.go(-60);
            if(out.length===3){history.pushState('fork','','#fork');history.forward()}
          });
          setTimeout(()=>{
            for(let i=0;i<80;i++)history.pushState(i,'','#same');
            history.go(-63);
          },0)</script>""",commands='tick 16 16\n'), [[16,79,19],"fork",5])

    def test_native_back_crosses_full_history_window(self):
        self.assertEqual(self.probe("[out,history.state,history.length]", """
          <script>var out=[];
          history.replaceState(0,'','/0');
          for(let i=1;i<=6;i++)history.pushState(i,'','/'+i);
          addEventListener('popstate',e=>out.push(e.state));</script>""",
          commands='back\n'*6+'forward\n'*6),
          [[5,4,3,2,1,0,1,2,3,4,5,6],6,7])

    def test_parser_history_keeps_positions_not_operation_log(self):
        self.assertEqual(self.probe("[n,history.length,history.state,out]", """
          <script>var out=[],n=0;
          addEventListener('popstate',e=>out.push(e.state));
          for(;n<80;n++){
            history.pushState(null,'','#s'+n);
            history.replaceState(n,'','#s'+n);
          }
          setTimeout(()=>history.go(-63),0);
          </script>""", commands='tick 12 16\n'), [80,64,16,[16]])

    def test_history_recovers_after_timer_pressure(self):
        self.assertEqual(self.probe("[out,history.state]", """
          <script>var out=[],ids=[];
          history.replaceState(0,'');history.pushState(1,'');history.pushState(2,'');
          addEventListener('popstate',e=>out.push(e.state));
          for(let f=()=>{},t;t=setTimeout(f,10000);)ids.push(t);
          history.back();history.back();history.forward();
          ids.forEach(clearTimeout);out.push('sync');</script>""", commands='tick 12 16\n'),
          [['sync',1,0,1],1])

    def test_scrollend_recovers_after_timer_pressure(self):
        self.assertEqual(self.probe("[out,scrollY]", """
          <div style="height:3000px"></div><script>var ids=[],out=[];
          document.addEventListener('scrollend',()=>out.push(scrollY));
          for(let f=()=>{},t;t=setTimeout(f,10000);)ids.push(t);
          scrollTo(0,50);scrollTo(0,100);</script>""",
          commands='tick 12 16\njs (ids.forEach(clearTimeout),true)\ntick 12 16\n'),
          [[100],100])

    def test_element_scroll_drain_recovers_and_can_queue_again(self):
        self.assertEqual(self.probe("out", """
          <div id=panel style="height:50px;overflow:auto"><div style="height:600px">Text</div></div>
          <script>var ids=[],out=[],p=document.getElementById("panel");
          p.addEventListener('scroll',()=>out.push(p.scrollTop));
          p.addEventListener('scrollend',()=>out.push(-p.scrollTop));
          function fill(){
            for(let f=()=>{},t;t=setTimeout(f,10000);)ids.push(t);
            p.scrollTop=20;p.scrollTop=80;
          }</script>""", commands='tick 3 16\njs fill()\ntick 6 16\n'
          'js (ids.forEach(clearTimeout),true)\ntick 12 16\n'
          'js (p.scrollTop=140)\ntick 12 16\n'), [80,-80,140,-140])

    def test_history_does_not_reuse_mutated_state(self):
        self.assertEqual(self.probe("""
          [history.state.n,location.pathname,seen]
        """, """<script>
          var seen=0;
          history.replaceState({n:1},'', '/start');
          history.state.n=9;
          history.pushState({n:2},'', '/second');
          addEventListener('popstate',e=>seen=e.state.n);
          history.back();
        </script>""", commands='tick 4 16\n'), [1,'/start',1])

    def test_history_restores_position_after_script_traversal(self):
        self.assertEqual(self.probe("[scrollY,history.state]", """
          <div style="height:2300px"></div><script>
          setTimeout(()=>{
            scrollTo(0,300);history.replaceState(1,'');
            history.pushState(2,'','/two');scrollTo(0,800);history.back();
          },0);
          </script>""", commands='tick 5 16\n'), [300,1])

    def test_history_manual_scroll_restoration(self):
        self.assertEqual(self.probe("[scrollY,history.state]", """
          <div style="height:2300px"></div><script>
          history.scrollRestoration='manual';
          setTimeout(()=>{
            scrollTo(0,300);history.replaceState(1,'');
            history.pushState(2,'','/two');scrollTo(0,800);history.back();
          },0);
          </script>""", commands='tick 5 16\n'), [800,1])

    def test_browser_back_respects_the_view_after_popstate(self):
        # A new entry can even reuse the same URL and physical history slot.
        for setup, expected in (
                ("", [300, 1]),
                ("history.scrollRestoration='manual'", [800, 1]),
                ("history.scrollRestoration='manual';onpopstate=()=>scrollTo(0,450)", [450, 1]),
                ("onpopstate=()=>{history.pushState(3,'');scrollTo(0,530)}", [530, 3]),
                ("onpopstate=()=>{history.replaceState(4,'');scrollTo(0,550)}", [550, 4]),
                ("onpopstate=()=>document.querySelector('div').style.height='60px'", [0, 1])):
            with self.subTest(setup=setup):
                self.assertEqual(self.probe("[scrollY,history.state]", """
                  <div style="height:2300px"></div><script>
                  """ + setup + """;
                  setTimeout(()=>{
                    scrollTo(0,300);history.replaceState(1,'');
                    history.pushState(2,'','/two');scrollTo(0,800);
                  },0);
                  </script>""", commands='tick 5 16\nback\ntick 3 16\n'), expected)

    def test_find_scrolls_inner_panel(self):
        self.assertEqual(self.probe("""
          (()=>{const p=document.querySelector('#panel'), t=document.querySelector('#target');
            return [p.scrollTop>0,t.getBoundingClientRect().bottom<=p.getBoundingClientRect().bottom,
                    p.getBoundingClientRect().bottom>0];})()
        """, '<div id=panel style="height:100px;overflow:auto"><div style="height:700px">A</div>'
             '<p id=target>FindMyTarget</p><div style="height:500px"></div></div>',
             commands='find FindMyTarget\ntick 2 16\n'), [True,True,True])

    def test_history_copies_state_before_atomic_commit(self):
        self.assertEqual(self.probe("""
          (() => { const initial={value:{n:1}, map:new Map([['a',2]])};
            initial.self=initial;
            history.replaceState(initial,''); initial.value.n=3;
            const retained=history.state, before=location.href, length=history.length;
            let error; try { history.pushState(()=>{},'','/not-committed'); }
            catch (e) { error=e.name; }
            return [retained.value.n,retained.map.get('a'),retained.self===retained,
                    error,location.href===before,history.length===length,
                    history.state===retained]; })()
        """), [1, 2, True, "DataCloneError", True, True, True])

    def test_cursor_strict_progression_in_both_directions(self):
        result = self.probe("out", until="out.length === 8", body="""
          <script>globalThis.out=[];
            const r=indexedDB.open('cursor-order-fixture',1);
            r.onupgradeneeded=()=>{const s=r.result.createObjectStore('values');
              for (const key of [1,2,3,4]) s.put('v',key);};
            r.onsuccess=()=>{const db=r.result,t=db.transaction('values'),
                s=t.objectStore('values');
              function check(direction,other,end) {
                const q=s.openCursor(null,direction);
                q.onsuccess=()=>{const c=q.result;
                  if (!c) return;
                  if (c.key===end) {out.push(direction+':'+c.key);return;}
                  for (const key of [c.key,other,{}]) {
                    try {c.continue(key);out.push('accepted');}
                    catch(e) {out.push(e.name);}
                  }
                  try {c.continue(end);} catch(e) {out.push(direction+':'+e.name);}
                };
              }
              check('next',0,3); check('prev',5,2);
              t.oncomplete=()=>db.close();
            };</script>""")
        self.assertEqual(sorted(result), ["DataError"] * 6 + ["next:3", "prev:2"])

    def test_detached_radio_and_shadow_root_are_separate(self):
        self.assertEqual(self.probe("""
          (()=> {const live=document.querySelector('#live'), x=document.createElement('input');
            x.type='radio';x.name='mode';x.click();
            const parent=document.createElement('div');
            const y=document.createElement('input');y.type='radio';y.name='mode';
            parent.append(x,y); y.checked=true;
            const root=document.querySelector('#shadow').attachShadow({mode:'open'});
            root.innerHTML='<input type=radio name=mode>';
            const z=root.querySelector('input');z.checked=true;
            return [live.checked,x.checked,y.checked,z.checked]; })()
        """, """<input id=live type=radio name=mode checked><div id=shadow></div>"""),
            [True, False, True, True])

    def test_explicit_form_owners_partition_radio_group(self):
        self.assertEqual(self.probe("""
          (()=>{const a=document.querySelector('#a'), b=document.querySelector('#b'),
            c=document.querySelector('#c');c.checked=true;
            return [a.checked,b.checked,c.checked,
                    a.defaultChecked,b.defaultChecked,c.defaultChecked];})()
        """, """<form id=one><input id=a name=mode type=radio checked></form>
                  <form id=two><input id=b name=mode type=radio checked></form>
                  <input id=c name=mode type=radio form=one>"""),
            [False, True, True, True, True, False])

    def test_checked_default_stays_in_attribute_and_live_state_in_selector(self):
        self.assertEqual(self.probe("""
          (()=>{
            const x=document.querySelector('#check'), label=document.querySelector('#label');
            x.checked=false; x.removeAttribute('checked');x.setAttribute('checked','');
            const before=[x.checked,x.defaultChecked,x.matches('[checked]'),
                 x.matches(':checked'),getComputedStyle(label).color];
            x.form.reset();
            return [before,x.checked,x.matches(':checked'),getComputedStyle(label).color];
          })()
        """, """<style>#label{color:rgb(1, 2, 3)}
                    #check:checked + #label{color:rgb(4, 5, 6)}</style>
                  <form><input id=check type=checkbox checked><label id=label>Choice</label></form>"""),
            [[False, True, True, False, "rgb(1, 2, 3)"], True, True, "rgb(4, 5, 6)"])

    def test_native_checkbox_click_does_not_publish_an_attribute_mutation(self):
        self.assertEqual(self.probe("""
          (()=>{const x=document.querySelector('#check');
          return [x.checked,x.defaultChecked,x.matches(':checked'),observed];})()
        """, """<input id=check type=checkbox>
                  <script>globalThis.observed=0;
                    new MutationObserver(records=>{observed+=records.length;})
                      .observe(document.querySelector('#check'),{attributes:true,
                        attributeFilter:['checked']});</script>""",
            commands="focus-next\nactivate\n"), [True, False, True, 0])

    def test_cancelled_click_leaves_listener_default_change_but_rolls_back_live_value(self):
        self.assertEqual(self.probe("""
          (()=>{const x=document.querySelector('input');
            x.onclick=event=>{event.preventDefault();x.defaultChecked=true;};
            x.click();
            return [x.checked,x.defaultChecked,x.matches('[checked]'),
                    x.matches(':checked')];})()
        """, '<input type=checkbox>'), [False, True, True, False])

    def test_programmatic_length_is_not_user_validation(self):
        self.assertEqual(self.probe("""
          (()=>{const x=document.querySelector('#text'), y=document.querySelector('#area');
            x.value='xy'; y.value='long';
            return [x.validity.tooShort, x.checkValidity(),
              y.validity.tooLong,y.checkValidity()];})()
        """, '<input id=text minlength=4><textarea id=area maxlength=2></textarea>'),
            [False, True, False, True])

    def test_trusted_edit_enables_length_validation_until_programmatic_write(self):
        self.assertEqual(self.probe("""
          (()=>{const x=document.querySelector('input');
            const afterEdit=[x.value,x.validity.tooShort,x.checkValidity()];
            x.value='y';
            return [afterEdit,[x.value,x.validity.tooShort,x.checkValidity()]];
          })()
        """, '<input minlength=4>', commands="focus-next\ntype x\n"),
            [["x", True, False], ["y", False, True]])

    def test_email_and_input_value_normalization(self):
        self.assertEqual(self.probe("""
          (()=>{const inputs=[...document.querySelectorAll('input')],
              [number,date,url,color,email,multiple]=inputs, initial=inputs.map(x=>x.value);
              number.value='0x10';date.value='2024-02-29';color.value='#A0b1C2';
              return [initial,[number.value,date.value,color.value],
                      email.checkValidity(),multiple.checkValidity()];})()
        """, """<input type=number value=broken><input type=date value=2024-02-30>
                <input type=url value=" https://example.test/ ">
                <input type=color value=no><input type=email value=" me@localhost ">
                <input type=email multiple value=" a@example.test, b@example.test ">"""),
            [["", "", "https://example.test/", "#000000", "me@localhost",
              "a@example.test,b@example.test"], ["", "2024-02-29", "#a0b1c2"], True, True])

    def test_formdata_keeps_files_and_direction_fields(self):
        self.assertEqual(self.probe("""
          (()=>{const f=document.querySelector('form'), input=f.querySelector('#file');
            const row=value=>[value instanceof File,value.name,value.size,value.type];
            const initial=new FormData(f);
            input.files=new FileList([new File(['x'],'sample.txt',{type:'text/plain'})]);
            const data=new FormData(f), files=[row(initial.get('file')),row(data.get('file'))];
            input.value='';
            return [files,data.get('notes.dir'),data.get('words.dir'),data.get('tel.dir'),
                    row(new FormData(f).get('file'))];})()
        """, """<form dir=rtl><input type=file id=file name=file>
          <textarea dir=auto name=notes dirname=notes.dir>123 مرحبا</textarea>
          <input name=words dirname=words.dir value=hello>
          <input type=tel name=tel dirname=tel.dir value=1></form>"""),
            [[[True, "", 0, "application/octet-stream"],
              [True, "sample.txt", 1, "text/plain"]],
             "rtl", "rtl", "ltr", [True, "", 0, "application/octet-stream"]])

    def test_formdata_iterators_and_entry_conversion(self):
        self.assertEqual(self.probe(r"""
          (()=>{const f=new FormData();
            f.append('a','one');f.append('b','two');
            const k=f.keys(),v=f.values(),e=f.entries();
            k.next();v.next();e.next(); f.delete('a'); f.set('c','three');
            const attempt=fn=>{try{fn();return 'accepted';}catch(error){return error.name;}};
            const methods=[attempt(()=>f.append('x','str','x.txt')),
                           attempt(()=>f.set('x','str',undefined))];
            const iterators=[k.next().value,v.next().value,e.next().value];
            f.append('\uD800','\uDC00');
            return [iterators,methods,f.has('x'),f.get('\uD800').charCodeAt(0),
              f.has('\uFFFD')];})()
        """), [["c", "three", ["c", "three"]], ["TypeError", "TypeError"],
                False, 65533, True])


if __name__ == "__main__":
    unittest.main()
