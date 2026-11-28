/* Wylyn3D — destination editor for newly created Bambuddy spools.
   No timer. Stock is the default on creation; AMS is inventory-only. */
(() => {
  'use strict';
  const root = document.getElementById('w3-created-spool-destinations');
  if (!root) return;
  const q=(name)=>root.querySelector('[data-w3-destination="'+name+'"]');
  let spoolId=0;
  const api=async (path,init={})=>{
    const r=await fetch(path,{headers:{'Content-Type':'application/json'},credentials:'same-origin',...init});
    const data=await r.json().catch(()=>({}));
    if(!r.ok) throw Error(typeof data.detail==='string'?data.detail:`HTTP ${r.status}`);
    return data;
  };
  const say=(message)=>{q('status').textContent=message};
  const option=(value,label)=>{const node=document.createElement('option');node.value=String(value);node.textContent=label;return node};
  const printer=q('printer'),slot=q('slot');
  async function loadPrinters(){
    const data=await api('/api/spool/destinations/options?spool_id='+encodeURIComponent(spoolId));
    printer.replaceChildren(option('','Choisir une imprimante'));
    for (const p of data.printers || []) printer.append(option(p.id,p.name));
    slot.replaceChildren(option('','Choisir d’abord une imprimante'));
  }
  printer.addEventListener('change',async()=>{
    slot.replaceChildren(option('','Chargement…'));
    if(!printer.value){slot.replaceChildren(option('','Choisir une imprimante'));return}
    try{
      const data=await api('/api/spool/destinations/options?spool_id='+encodeURIComponent(spoolId)+'&printer_id='+encodeURIComponent(printer.value));
      slot.replaceChildren(option('','Choisir un slot réellement présent'));
      for(const x of data.slots || []){
        const node=option(x.ams_id+':'+x.tray_id,x.label+(x.assigned_spool_id?' — occupé #'+x.assigned_spool_id:''));
        node.disabled=Boolean(x.assigned_spool_id && Number(x.assigned_spool_id)!==spoolId);
        slot.append(node);
      }
      if(!data.slots?.length) say('Aucun slot AMS confirmé pour cette imprimante.');
    }catch(e){say(e.message);slot.replaceChildren(option('','Slots indisponibles'))}
  });
  async function apply(destination){
    if(!spoolId) return;
    const body={spool_id:spoolId,destination};
    if(destination==='ams'){
      const [a,t]=slot.value.split(':').map(Number);
      if(!printer.value || !slot.value || !Number.isInteger(a)||!Number.isInteger(t)){
        say('Sélectionne une imprimante et un slot libre.');return;
      }
      body.printer_id=Number(printer.value);body.ams_id=a;body.tray_id=t;
    }
    root.querySelectorAll('button').forEach(b=>{b.disabled=true});
    say('Affectation en cours…');
    try{
      const result=await api('/api/spool/destinations/apply',{method:'POST',body:JSON.stringify(body)});
      say('Bobine #'+spoolId+' : '+(destination==='ams'?'affectée AMS':destination==='external'?'support extérieur':'Stock')+' — confirmé dans Bambuddy.');
      window.dispatchEvent(new Event('wylyn3d:spools-changed'));
      if(result.destination==='ams') await loadPrinters();
    }catch(e){say('Échec : '+e.message+' — possibilité de réessayer sans recréer la bobine.');}
    finally{root.querySelectorAll('button').forEach(b=>{b.disabled=false})}
  }
  root.addEventListener('click',e=>{
    const b=e.target.closest('[data-w3-apply]');
    if(b && root.contains(b)) apply(b.dataset.w3Apply);
  });
  window.addEventListener('w3:spool-created', async(e)=>{
    spoolId=Number(e.detail?.spoolId)||0;
    if(!spoolId)return;
    root.hidden=false;
    say('Bobine #'+spoolId+' créée dans Bambuddy, Stock par défaut. Tu peux la déplacer vers l’AMS ou le support extérieur.');
    try{await loadPrinters()}catch(error){say('Bobine créée en Stock ; imprimantes indisponibles : '+error.message)}
  });
})();
