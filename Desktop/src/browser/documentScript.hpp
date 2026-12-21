#pragma once
#include <QJsonDocument>
#include <QJsonObject>

namespace lyra::desktop::browser {
// Fixed vocabulary shared by CDP and WebView. Input is serialized data,
// never a fragment of JavaScript. Node references are CSS paths, not handles.
inline QString documentScript(const QJsonObject &args) {
  return QStringLiteral(R"JS(((a)=>{
    try {
      if (!["https:","http:"].includes(location.protocol)) throw Error("Expected HTTP(S)");
      const result = value => ({value});
      const fail = msg => {throw Error(msg)};
      const locate = path => {
        let root=document, node, x=0, y=0;
        const parts=path.split(" >>> ");
        for(let i=0;i<parts.length;i++){
          node=root.querySelector(parts[i]);
          if(!node) return {};
          if(i===parts.length-1) break;
          if(node.shadowRoot) root=node.shadowRoot;
          else if(node.contentDocument) {
            const r=node.getBoundingClientRect();
            x+=r.left+node.clientLeft; y+=r.top+node.clientTop;
            root=node.contentDocument;
          } else fail("Expected an open shadow root or same-origin frame");
        }
        return {node,x,y};
      };
      const {node:n,x,y}=a.selector?locate(a.selector):{node:document.body,x:0,y:0};
      const visible = e => {
        if(!e || !e.getClientRects().length) return false;
        const style=e.ownerDocument.defaultView.getComputedStyle(e);
        return style.visibility==="visible" && style.opacity!=="0";
      };
      const enabled = e => visible(e) && !e.matches(":disabled,[aria-disabled=true]") && !e.closest("[inert]");
      const text = e => (e.innerText ?? e.textContent ?? "").trim();
      if(a.action==="wait"){
        const complete=document.readyState==="complete";
        const condition=a.condition;
        const ok=condition==="ready"?complete:condition==="url"?location.href===a.url:
          condition==="present"?!!n:condition==="absent"?!n:condition==="visible"?visible(n):
          condition==="enabled"?enabled(n):condition==="hidden"?!visible(n):
          condition==="text"?!!n && text(n).includes(a.text):false;
        if(condition==="stable"){
          let hash=0, html=document.documentElement.outerHTML;
          for(let i=0;i<html.length;++i) hash=(hash*31+html.charCodeAt(i))|0;
          return result({ok:complete,stamp:[location.href,html.length,hash,document.body?.scrollHeight]});
        }
        return result({ok});
      }
      if(!n) fail("No matching element");
      const limit=16000;
      if(a.action==="read") {
        const s=text(n);
        return result({text:s.slice(0,limit),truncated:s.length>limit});
      }
      if(a.action==="links"){
        const links=n.querySelectorAll("a[href]");
        return result({count:links.length,links:Array.from(links).slice(0,100).map(e=>({text:text(e).slice(0,256),url:e.href.slice(0,2048)}))});
      }
      if(a.action==="table"){
        const table=n.matches("table")?n:n.querySelector("table");
        if(!table) fail("No matching table");
        return result({count:table.rows.length,rows:Array.from(table.rows).slice(0,100).map(row=>Array.from(row.cells).slice(0,30).map(c=>text(c).slice(0,256)))});
      }
      if(a.action==="snapshot"){
        const items=[];
        function path(e) {
          const parts=[];
          for(let p=e;p;p=p.parentElement){
            if(p.id && p.getRootNode().querySelectorAll("#"+CSS.escape(p.id)).length===1){
              parts.unshift("#"+CSS.escape(p.id));break;
            }
            let index=1;
            for(let s=p.previousElementSibling;s;s=s.previousElementSibling) ++index;
            parts.unshift(":nth-child("+index+")");
          }
          return parts.join(">");
        }
        const prefix=a.selector && a.selector.includes(" >>> ")? a.selector.slice(0,a.selector.lastIndexOf(" >>> ")+5):"";
        const nodes=n.querySelectorAll("a[href],button,input,textarea,select,summary,[role],[contenteditable=true],[tabindex],iframe");
        for(const e of nodes){
          if(!visible(e)) continue;
          const r=e.getBoundingClientRect();
          items.push({id:items.length+1,selector:prefix+path(e),role:e.getAttribute("role")||e.localName,
            name:(e.getAttribute("aria-label")||e.labels?.[0]?.innerText||e.placeholder||text(e)).slice(0,160),
            disabled:!enabled(e),checked:e.checked,x:x+r.x,y:y+r.y,width:r.width,height:r.height});
          if(items.length===150)break;
        }
        return result({items,viewport:innerWidth,truncated:items.length===150});
      }
      if(a.action==="clip"){
        const r=n.getBoundingClientRect();
        return result({x:x+r.left+scrollX,y:y+r.top+scrollY,width:r.width,height:r.height});
      }
      if(!enabled(n))fail("Target is hidden or disabled");
      n.scrollIntoView({block:"center",behavior:"instant"});
      if(a.action==="click"){
        n.click();return result({dispatched:true});
      }
      if(a.action==="submit"){
        const form=n.form || n.closest("form");
        if(!form || !form.reportValidity())fail("Missing or invalid form");
        form.requestSubmit();return result({dispatched:true});
      }
      if(a.action==="check"){
        if(!n.matches("input[type=checkbox],input[type=radio]")) fail("Expected checkbox or radio");
        if(n.checked!==a.checked)n.click();
        if(n.checked!==a.checked) fail("Choice was not accepted");
        return result({checked:n.checked});
      }
      const w=n.ownerDocument.defaultView;
      n.focus();
      if(a.action==="select"){
        if(!n.matches("select") || !Array.from(n.options).some(o=>o.value===a.text && !o.matches(":disabled")))fail("No enabled option");
      }else if(a.action==="fill"){
        if(n.isContentEditable){
          n.textContent=a.text;
        } else if(n.readOnly || !(n.matches("textarea") || (n.matches("input") &&
            ["text","email","search","url","tel","number","date","time","month","week","datetime-local"].includes(n.type))))
          fail("Expected editable non-password field");
      }else fail("Unknown action");
      if(!n.isContentEditable) {
        const proto=n.matches("select")?w.HTMLSelectElement.prototype:n.matches("textarea")?w.HTMLTextAreaElement.prototype:w.HTMLInputElement.prototype;
        Object.getOwnPropertyDescriptor(proto,"value").set.call(n,a.text);
      }
      n.dispatchEvent(new w.Event("input",{bubbles:true,composed:true}));
      n.dispatchEvent(new w.Event("change",{bubbles:true}));
      if((n.isContentEditable?n.textContent:n.value)!==a.text)fail("Value was not accepted");
      return result({updated:true});
    }catch(e){return {error:String(e.message).slice(0,512)}}
  })()JS") +
         QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)) +
         ')';
}
} // namespace lyra::desktop::browser
