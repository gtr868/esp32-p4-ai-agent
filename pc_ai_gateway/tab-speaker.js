(() => {
  const el = id => document.getElementById(id);
  const status = el('tabAudioStatus');
  if (!status || !el('tabSearch') || !el('tabConnect')) {
    window.musicPlayer = { active: false, disconnected: false, render() {}, dispatch() {}, play() {}, boardState() {} };
    return;
  }
  let session = null;
  let commands = Promise.resolve();
  let lastBoardSeq = null;
  let lastBoardPoll = 0;
  let disconnected = false;

  function enqueue(fn) {
    commands = commands.then(fn).catch(e => { status.textContent = e.message; toast(e.message); });
    return commands;
  }

  async function post(path, action, s, body, extra = '') {
    const r = await fetch('/api/gw/' + path + '?action=' + action + '&sid=' + s.id + extra, {
      method: 'POST', body, signal: AbortSignal.timeout(path === 'browser-media' ? 8000 : 6500)
    });
    const data = await r.json();
    if (!r.ok) {
      const error = new Error(data.error || '音乐控制请求失败');
      error.status = r.status;
      throw error;
    }
    return data;
  }

  function render() {
    const s = session;
    el('tabBoard').disabled = s?.output === 'board';
    el('tabPC').disabled = !s || s.output === 'pc';
    el('tabRandom').disabled = !s;
    el('tabDisconnect').disabled = !s;
    if (!s?.source) return;
    const local = !!s.audio;
    const title = local ? curMusic.tracks.find(t => t.id === s.idx)?.title : '已共享的歌曲标签页';
    el('musicTitle').textContent = (local && s.audio.paused ? '已暂停 · ' : '') + (title || '曲库歌曲');
    el('musicSrc').textContent = s.output === 'board' ? '输出：小P喇叭' : '输出：电脑';
    el('mPlayPause').textContent = local ? (s.audio.paused ? '播放' : '暂停') : '播放 / 暂停';
  }

  function detach(s, reason) {
    if (session !== s) return;
    session = null;
    disconnected = true;
    clearInterval(s.heartbeat);
    s.node && (s.node.port.onmessage = null);
    s.stream?.getTracks().forEach(t => t.stop());
    if (s.audio) { s.audio.onended = null; s.audio.pause(); s.audio.removeAttribute('src'); s.audio.load(); }
    s.context?.close().catch(() => {});
    const released = post('player-owner', 'release', s).catch(() => {});
    if (s.output === 'board') post('tab-audio', 'stop', s).catch(() => {});
    renderMusic(curMusic);
    status.textContent = reason;
    render();
    return released;
  }

  function drain(s) {
    if (s.sending) return;
    s.sending = (async () => {
      while (s.queue.length && session === s && s.output === 'board') {
        const payload = new Blob(s.queue.splice(0, 8));
        try {
          await post('tab-audio', 'pcm', s, payload);
          s.failures = 0;
        } catch (e) {
          if (session !== s || s.output !== 'board') return;
          if (++s.failures >= 3 || (e.status && ![409,502,503,504].includes(e.status))) throw e;
          // A timeout can follow successful delivery. Recover with fresh audio.
          if (e.status === 409) await post('tab-audio', 'start', s);
        }
      }
    })().catch(e => detach(s, '音频连接中断 · ' + e.message)).finally(() => { s.sending = null; });
  }

  async function output(s, dest) {
    if (dest === 'random') dest = crypto.getRandomValues(new Uint8Array(1))[0] % 2 ? 'board' : 'pc';
    if (s.output === dest) return;
    s.gain.gain.value = 0;
    if (dest === 'board') {
      try {
        try { await post('tab-audio', 'start', s); }
        catch (e) {
          if (e.status !== 502) throw e;
          await post('tab-audio', 'start', s);
        }
      }
      catch (e) { s.gain.gain.value = 1; throw e; }
      if (session !== s) { await post('tab-audio', 'stop', s); return; }
      s.output = 'board';
    } else {
      const wasBoard = s.output === 'board';
      s.output = 'switching';
      s.queue.length = 0;
      await s.sending;
      if (session !== s) return;
      if (wasBoard) {
        try { await post('tab-audio', 'stop', s); }
        catch (e) {
          // A disconnected device releases its stream after four seconds.
          await new Promise(resolve => setTimeout(resolve, 4100));
          if (session !== s) return;
        }
      }
      s.gain.gain.value = 1;
      s.output = 'pc';
    }
    render();
    status.textContent = '当前输出：' + (dest === 'board' ? '小P喇叭' : '电脑') + ' · 可在小P大屏「音频」中切换';
  }

  async function begin(stream, dest, idx) {
    if (session) await detach(session, '正在切换音源');
    const s = {id:(crypto.getRandomValues(new Uint32Array(1))[0] || 1).toString(16).padStart(8, '0'),
      stream, output:'', queue:[], failures:0, idx};
    session = s;
    disconnected = false;
    try {
      await post('player-owner', 'hold', s);
      s.heartbeat = setInterval(() => post('player-owner', 'hold', s).catch(e => detach(s, e.message)), 5000);
      s.context = new AudioContext({sampleRate: 16000});
      const ctx = s.context;
      if (stream) {
        stream.getTracks().forEach(t => t.onended = () => detach(s, '已结束共享，声音回到原网页'));
        s.source = ctx.createMediaStreamSource(new MediaStream(stream.getAudioTracks()));
      } else {
        s.audio = new Audio();
        s.source = ctx.createMediaElementSource(s.audio);
        s.audio.onended = () => enqueue(() => session === s && transport('next'));
      }
      await ctx.audioWorklet.addModule('/tab-pcm.js');
      if (session !== s) return;
      s.gain = ctx.createGain();
      s.gain.gain.value = 0;
      s.source.connect(s.gain).connect(ctx.destination);
      s.node = new AudioWorkletNode(ctx, 'tab-pcm', {channelCount:1, channelCountMode:'explicit'});
      s.node.port.onmessage = ({data}) => {
        if (session !== s || s.output !== 'board') return;
        // Bound latency on a congested hotspot and keep the selected output.
        if (s.queue.length >= 16) s.queue.splice(0, 8);
        s.queue.push(data); drain(s);
      };
      s.source.connect(s.node).connect(ctx.destination);
      await ctx.resume();
      await output(s, dest);
      if (s.audio) await selectTrack(s, idx);
    } catch (e) { detach(s, e.message); throw e; }
  }

  async function selectTrack(s, idx) {
    const tracks = curMusic.tracks || [];
    if (!tracks.some(t => t.id === idx)) throw new Error('曲目已变更，请重新选择');
    s.idx = idx;
    s.audio.src = '/api/gw/track-file?id=' + idx;
    await s.audio.play();
    render();
  }

  async function transport(action) {
    const s = session;
    if (!s) return;
    if (action === 'stop') {
      if (s.stream) await transport('pause');
      await detach(s, '已停止播放');
      return;
    }
    if (!s.audio) {
      const browser = navigator.userAgent.includes('Edg/') ? 'edge' : 'chrome';
      await post('browser-media', action, s, null, '&browser=' + browser);
      toast('浏览器播放器已接受操作');
      return;
    }
    if (action === 'prev' || action === 'next') {
      const tracks = curMusic.tracks;
      const n = tracks.findIndex(t => t.id === s.idx);
      await selectTrack(s, tracks[(n + tracks.length + (action === 'next' ? 1 : -1)) % tracks.length].id);
    } else if (action === 'pause' || (action === 'toggle' && !s.audio.paused)) {
      s.audio.pause();
    } else {
      await s.audio.play();
    }
    render();
  }

  function dispatch(action) {
    const s = session;
    if (!s) return;
    return enqueue(() => session === s && (['pc','board','random'].includes(action) ? output(s, action) : transport(action)));
  }
  window.musicPlayer = {
    get active() { return !!session?.source; }, render, dispatch,
    get disconnected() { return disconnected; },
    play: (idx, dest) => enqueue(async () => {
      if (session?.audio) {
        await output(session, dest);
        if (session.idx !== idx) await selectTrack(session, idx);
        else await session.audio.play();
        render();
      } else {
        if (curMusic.playing) await fetch('/api/gw/music', {method:'POST', body:JSON.stringify({action:'stop'})});
        await begin(null, dest, idx);
      }
    }),
    boardState(b) {
      if (!Array.isArray(b.player_actions)) return;
      const seq = b.player_seq, actions = b.player_actions;
      const now = Date.now();
      if (session?.source && lastBoardSeq !== null && seq > lastBoardSeq && seq - lastBoardSeq <= actions.length && now-lastBoardPoll < 10000) {
        const names = ['', 'pc','board','random','prev','toggle','next','pause','resume','stop'];
        for (let n = lastBoardSeq; n < seq; n++) dispatch(names[actions[n % actions.length]]);
      }
      lastBoardSeq = seq; lastBoardPoll = now;
    }
  };

  el('tabSearch').onclick = () => {
    const input = el('musicQuery'), query = input.value.trim();
    if (!query) return input.focus();
    window.open('https://search.bilibili.com/all?keyword=' + encodeURIComponent(query), '_blank', 'noopener');
  };
  async function connectTab() {
    if (!navigator.mediaDevices?.getSupportedConstraints().suppressLocalAudioPlayback) throw new Error('请用 Chrome 或 Edge 打开本机控制台');
    const stream = await navigator.mediaDevices.getDisplayMedia({
      video:{displaySurface:'browser',frameRate:1}, audio:{suppressLocalAudioPlayback:true},
      selfBrowserSurface:'exclude',surfaceSwitching:'exclude',systemAudio:'exclude'
    });
    const [video] = stream.getVideoTracks();
    if (video.getSettings().displaySurface !== 'browser' || !stream.getAudioTracks()[0]?.getSettings().suppressLocalAudioPlayback) {
      stream.getTracks().forEach(t => t.stop()); throw new Error('请选择歌曲标签页并勾选共享音频');
    }
    video.enabled = false;
    await enqueue(() => begin(stream, 'board'));
  }
  el('tabConnect').onclick = () => connectTab().catch(e => {status.textContent = e.name === 'NotAllowedError' ? '已取消共享' : e.message;});
  el('tabBoard').onclick = () => session ? dispatch('board') : el('tabConnect').click();
  el('tabPC').onclick = () => dispatch('pc');
  el('tabRandom').onclick = () => dispatch('random');
  el('tabDisconnect').onclick = () => enqueue(() => session && detach(session, '已结束连接'));
  window.addEventListener('pagehide', () => {
    if (!session) return;
    navigator.sendBeacon('/api/gw/player-owner?action=release&sid=' + session.id);
    if (session.output === 'board') navigator.sendBeacon('/api/gw/tab-audio?action=stop&sid=' + session.id);
    session.stream?.getTracks().forEach(t => t.stop());
  });
  render();
})();
