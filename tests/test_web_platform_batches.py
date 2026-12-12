"""Browser-level interoperability tests for bounded web platform APIs."""
import unittest

from test_form_state_audit import WebStateTest as _Lab


class PlatformTest(unittest.TestCase):
    run_lab = _Lab.run_lab
    probe = _Lab.probe

    def test_select_clear(self):
        self.assertEqual(self.probe("""
          (()=>{let s=document.querySelector('select');s.selectedIndex=-1;
            return [s.selectedIndex,s.value,s.options.namedItem('')===null]})()
        """, "<select><option selected>A<option selected>B</select>"), [-1, "", True])

    def test_live_radio_group_and_method_names(self):
        self.assertEqual(self.probe("""
          (()=>{const f=document.forms[0],l=f.elements,q=l.q;
            q.value='b';const chosen=q.value;
            l[0].remove();const one=l.q===q[0]&&q.length===1;
            f.insertAdjacentHTML('beforeend','<input name=q type=radio value=c>');
            q.value='c';return [chosen,one,q.length,q.value,l.length,
              l.namedItem('item')===l[1],l.namedItem('length')===l[2]]})()
        """, """<form><input type=radio name=q value=a><input type=radio name=q value=b>
          <input name=item><input name=length></form>"""), ['b', True, 2, 'c', 4, True, True])

    def test_history_prunes_forward_and_preserves_snapshots(self):
        self.assertEqual(self.probe("out", """
          <script>globalThis.out=[];
          history.replaceState({n:1},''); history.state.n=8;
          history.pushState(2,'','#two');history.back();
          addEventListener('popstate',e=>{
            out.push(e.state.n);history.pushState(3,'','#three');history.forward();
            setTimeout(()=>out.push(history.state,history.length,location.hash),20);
          });</script>
        """, "out.length>=4"), [1,3,2,'#three'])

    def test_command_cancellation_and_explicit_target(self):
        self.assertEqual(self.probe("""
          (()=>{let b=document.querySelector('button'),d=document.querySelector('dialog');
            b.commandForElement=d;b.command='show-modal';
            d.addEventListener('command',e=>e.preventDefault(),{once:true});
            b.click();let cancelled=!d.open;b.click();let open=d.open;
            b.command='close';b.click();return [cancelled,open,d.open,d.closedBy]})()
        """, "<button type=button>Show</button><dialog></dialog>"), [True, True, False, "none"])

    def test_task_errors_and_delay(self):
        self.assertEqual(self.probe("out.sort()", """
          <script>globalThis.out=[];
          scheduler.postTask(()=>{throw Error('task')}).catch(e=>out.push(e.message));
          scheduler.postTask(()=>7,{delay:20}).then(n=>out.push(n));
          scheduler.postTask(()=>0,{priority:'no'}).catch(e=>out.push(e.name));
          const c=new AbortController();c.abort('stopped');
          scheduler.postTask(()=>0,{signal:c.signal}).catch(e=>out.push(e));</script>
        ""","out.length===4"),[7,"TypeError","stopped","task"])

    def test_range_limits_and_scroll(self):
        self.assertEqual(self.probe("""
          (()=>{let p=document.querySelector('p'),t=p.firstChild,r=document.createRange();
            r.setStart(t,1);r.setEnd(t,3);let a=r.getBoundingClientRect();
            r.collapse(true);const caret=r.getBoundingClientRect();
            let detached=document.createTextNode('foo');r.selectNodeContents(detached);
            return [a.width>0,caret.width===0,caret.height>0,r.getClientRects().length,
              getSelection()===document.getSelection(),getSelection() instanceof Selection]})()
        ""","<p>ABCDEFGHIJ</p>"),[True,True,True,0,True,True])

    def test_offscreen_resize_and_limits(self):
        self.assertEqual(self.probe("""
          (()=>{const s=new OffscreenCanvas(4,3),c=s.getContext('2d');
            c.fillRect(0,0,2,2);let failed;
            try{s.width=1e8}catch(e){failed=e.name}
            const width=s.width;s.height=5;
            return [failed,width,s.height,c.getImageData(0,0,1,1).data[3],
                    s.getContext('webgl')===null]})()
        """),["QuotaExceededError",4,5,0,True])

    def test_history_stages_privately_and_ignores_invalid_restoration(self):
        self.assertEqual(self.probe("""
          (() => {
            history.scrollRestoration='manual';
            history.scrollRestoration='invalid';
            const saved=Object.getOwnPropertyDescriptor(Array,Symbol.species);
            let probes=0;
            try {
              Object.defineProperty(Array,Symbol.species,{
                configurable:true, get(){ probes++;return Array; }
              });
              history.pushState(42,'','#after');
            } finally { Object.defineProperty(Array,Symbol.species,saved); }
            return [probes,history.state,history.scrollRestoration];
          })()
        """), [0,42,"manual"])

    def test_history_traversal(self):
        self.assertEqual(self.probe("out", """
          <script>globalThis.out=[];
          history.replaceState(1,''); history.pushState(2,'','#two');
          history.pushState(3,'','#three');
          addEventListener('popstate',e=>{
            out.push(e.state,location.hash);
            if(e.state===2) history.forward();
          });
          addEventListener('hashchange',()=>out.push('hash'));
          history.back();out.push(history.state);</script>
        """, "out.length>=7"), [3,2,"#two","hash",3,"#three","hash"])

    def test_declarative_controls(self):
        self.assertEqual(self.probe("""
          (()=>{let [b,d]=document.querySelectorAll('button'), p=b.popoverTargetElement;
            b.onclick=e=>e.preventDefault();b.click();let first=p.matches(':popover-open');
            b.onclick=null;b.click(); d.click();
            return [first,p.matches(':popover-open'),d.commandForElement.open,
                b.popoverTargetAction,d.command]})()
        """, """<button popovertarget=p>Menu</button><div popover id=p>Text</div>
          <button commandfor=d command=show-modal>Open</button><dialog id=d></dialog>"""),
          [False,True,True,"toggle","show-modal"])

    def test_scrollend(self):
        self.assertEqual(self.probe("out", """
          <div style="height:3000px"></div><script>globalThis.out=[];
          document.addEventListener('scrollend',e=>out.push(e.target===document,scrollY));
          scrollTo(0,80);scrollTo(0,100);</script>
        """, "out.length>0"), [True,100])

    def test_scheduler_order_cancel_and_yield(self):
        self.assertEqual(self.probe("out", """
          <script>globalThis.out=[];let c=new AbortController();
          scheduler.postTask(()=>out.push('low'),{priority:'background'});
          scheduler.postTask(()=>out.push('mid'));
          scheduler.postTask(()=>out.push('bad'),{signal:c.signal}).catch(e=>out.push(e.name));
          scheduler.postTask(()=>out.push('high'),{priority:'user-blocking'});
          c.abort();out.push('sync');scheduler.yield().then(()=>out.push('yield'));</script>
        """, "out.length>=6"), ['sync','AbortError','high','yield','mid','low'])

    def test_text_geometry(self):
        self.assertEqual(self.probe("""
          (()=>{const p=document.querySelector('p'), r=document.createRange(), t=p.firstChild;
            r.setStart(t,2);r.setEnd(t,4);
            let a=r.getBoundingClientRect(), b=p.getBoundingClientRect();
            r.selectNodeContents(t);let lines=r.getClientRects();
            return [a.width>0 && a.width<b.width, a.left>b.left, lines.length>1,
              lines[1]?.top>lines[0]?.top,lines.item(0)===lines[0]]})()
        """, "<p style='width:85px'>Hello world, this is a wrapping sentence.</p>"),
            [True]*5)

    def test_offscreen_2d(self):
        self.assertEqual(self.probe("out", """
          <script>globalThis.out=[];let s=new OffscreenCanvas(3,2),c=s.getContext('2d');
          c.fillStyle='red';c.fillRect(0,0,2,2);
          let dest=document.createElement('canvas').getContext('2d');dest.drawImage(s,0,0);
          out.push(c.canvas===s,s.getContext('2d')===c,dest.getImageData(0,0,1,1).data[0]);
          let bmp=s.transferToImageBitmap();out.push(bmp.width,c.getImageData(0,0,1,1).data[3]);
          c.drawImage(bmp,0,0);bmp.close();out.push(c.getImageData(0,0,1,1).data[0]);
          s.convertToBlob().then(b=>out.push(b.type));</script>
        """, "out.length===7"), [True,True,255,3,0,255,'image/png'])

    def test_live_form_names(self):
        self.assertEqual(self.probe("""
          (()=>{ const f=document.forms[0], list=f.elements, group=list.namedItem('q');
            const a=list.item(0); a.name='item'; f.lastChild.remove();
            return [list===f.elements, list.length, list.namedItem('item')===a,
              group.length, f.elements.namedItem('namedItem')===list[1]]; })()
        """, '<form><input name=q><input name=namedItem><input name=q></form>'),
            [True, 2, True, 0, True])

    def test_bounded_api_reuse(self):
        # Exercise limits in both shipping profiles. Query text only once
        # the first layout has published a real set of line boxes.
        cases = [
            ("history", """
                setTimeout(()=>{
                  for(let i=0;i<80;i++)history.pushState({v:i},'', '#s'+i);
                  history.back();
                },0);
            """, "history.state?.v===78", "history.length===64 && location.hash==='#s78'"),
            ("tasks", """
                const c=new AbortController();let callbacks=0;
                for(let i=0;i<128;i++) scheduler.postTask(()=>callbacks++,
                  {delay:10000,signal:c.signal}).catch(()=>{});
                scheduler.postTask(()=>callbacks++).catch(e=>globalThis.refused=e.name);
                c.abort();
                scheduler.postTask(()=>globalThis.done=true);
            """, "globalThis.done", "refused==='QuotaExceededError'&&callbacks===0"),
            ("bitmaps", """
                const s=new OffscreenCanvas(32,32),c=s.getContext('2d');
                for(let i=0;i<100;i++){
                  c.fillRect(0,0,10,10);const b=s.transferToImageBitmap();b.close();
                }
            """, "true", "c.getImageData(0,0,1,1).data[3]===0"),
            ("range", """
                const r=document.createRange();
                r.selectNodeContents(document.querySelector('p'));
            """, "true", "r.getClientRects().length===256"),
        ]
        for profile in ("strict", "realistic"):
            for name, setup, ready, check in cases:
                with self.subTest(profile=profile, api=name):
                    result = self.run_lab(
                        f"until 80 16 {ready}\njs {check}\nquit\n",
                        ("--psp-profile", profile),
                        "<meta charset=utf-8><p style='width:40px'>" +
                        "word " * 350 + f"</p><script>{setup}</script>",
                    )
                    self.assertEqual(result.returncode, 0, result.stdout)
                    self.assertIn('loop-js ok=yes value="true" error=""', result.stdout)
                    self.assertIn("interactive teardown=0", result.stdout)


del _Lab
if __name__ == '__main__':
    unittest.main()
