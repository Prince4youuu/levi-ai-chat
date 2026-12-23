(function(){
  var md=navigator.mediaDevices;
  if(window.__lvmed||!md||!window.LeviPhone||!LeviPhone.webMedia)return;
  window.__lvmed=1;
  var oG=md.getUserMedia?md.getUserMedia.bind(md):null,oE=md.enumerateDevices?md.enumerateDevices.bind(md):null;
  var AC=window.AudioContext||window.webkitAudioContext,ac=null,dest=null,nt=0,cv=null,cx=null,tick=0,pend={},seq=0,img=new Image();
  var MU=new Float32Array(256);for(var i=0;i<256;i++){var u=~i&255,s=u&128,e=(u>>4)&7,m=u&15,t=(((m<<3)+132)<<e)-132;MU[i]=(s?-t:t)/32768}
  function err(n,m){try{return new DOMException(m,n)}catch(x){var r=new Error(m);r.name=n;return r}}
  function ensureAC(){if(!ac){ac=new AC();dest=ac.createMediaStreamDestination()}if(ac.state==='suspended')ac.resume()}
  window.__am=function(b){
    if(!ac||!dest)return;
    try{
      var s=atob(b),n=s.length,buf=ac.createBuffer(1,n,16000),ch=buf.getChannelData(0);
      for(var i=0;i<n;i++)ch[i]=MU[s.charCodeAt(i)];
      var src=ac.createBufferSource(),now=ac.currentTime;src.buffer=buf;src.connect(dest);
      if(nt<now+0.02||nt>now+0.6)nt=now+0.08;
      src.start(nt);nt+=n/16000;
    }catch(e){}
  };
  img.onload=function(){if(!cv)return;if(cv.width!==img.width||cv.height!==img.height){cv.width=img.width;cv.height=img.height}cx.drawImage(img,0,0)};
  window.__gf=function(b){img.src='data:image/jpeg;base64,'+b};
  window.__lvres=function(id,r){var p=pend[id];if(!p)return;delete pend[id];p(r)};
  function ask(kind){return new Promise(function(res){var id='r'+(++seq);pend[id]=res;try{LeviPhone.webMedia(kind,id)}catch(e){res('error: '+e)}})}
  function hook(st,kind){st.getTracks().forEach(function(t){var o=t.stop.bind(t);t.stop=function(){o();try{LeviPhone.webMediaStop(kind)}catch(e){}}})}
  function bad(r){return r==='denied'?err('NotAllowedError','Permission denied'):err('NotReadableError',String(r))}
  function mic(c){
    var first=oG?oG({audio:c.audio}).catch(function(){return null}):Promise.resolve(null);
    return first.then(function(s){
      if(s)return s;
      return ask('mic').then(function(r){
        if(r!=='ok')throw bad(r);
        ensureAC();var st=new MediaStream(dest.stream.getAudioTracks());hook(st,'mic');return st;
      });
    });
  }
  function screen(){
    return ask('screen').then(function(r){
      if(r!=='ok')throw bad(r);
      if(!cv){cv=document.createElement('canvas');cv.width=426;cv.height=240;cx=cv.getContext('2d');cx.fillStyle='#000';cx.fillRect(0,0,426,240)}
      if(!tick)tick=setInterval(function(){try{cx.fillStyle=(cx.__f=!cx.__f)?'#000':'#010101';cx.fillRect(0,0,1,1)}catch(e){}},250);
      var st=cv.captureStream(10);hook(st,'screen');return st;
    });
  }
  md.getUserMedia=function(c){
    c=c||{};var w=[];
    if(c.audio)w.push(mic(c));
    if(c.video)w.push(screen());
    if(!w.length)return Promise.reject(new TypeError('Either audio or video must be requested'));
    return Promise.all(w.map(function(p){return p.then(function(s){return {s:s}},function(e){return {e:e}})})).then(function(rs){
      var out=new MediaStream(),bad=null;
      rs.forEach(function(r){if(r.e)bad=bad||r.e;else r.s.getTracks().forEach(function(t){out.addTrack(t)})});
      if(bad){out.getTracks().forEach(function(t){t.stop()});throw bad}
      return out;
    });
  };
  md.getDisplayMedia=function(){return screen()};
  md.enumerateDevices=function(){
    return (oE?oE():Promise.resolve([])).then(function(d){
      d=Array.prototype.slice.call(d);
      if(!d.some(function(x){return x.kind==='videoinput'}))d.push({kind:'videoinput',deviceId:'lv-screen',groupId:'lv',label:'Minecraft screen',toJSON:function(){return this}});
      if(!d.some(function(x){return x.kind==='audioinput'}))d.push({kind:'audioinput',deviceId:'lv-mic',groupId:'lv',label:'Phone microphone',toJSON:function(){return this}});
      return d;
    });
  };
})();
