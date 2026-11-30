// OpenDigitizer's launch screen: a logo, the runtime's download bar, the application's bar and a line of status.
// Load it after the page's `var Module = {...}` and before the runtime's script. The logo is `app_logo.svg` beside the
// page (`app_logo_dark.svg` in a dark colour scheme), else FAIR's. The application reports through `window.odSplash`
// (common/SplashScreen.hpp); one that never does sees the screen dismissed once the runtime has started.
(() => {
  const kDefaultLogo = `    <svg xmlns="http://www.w3.org/2000/svg" viewBox="60.50 66.00 279.49 243.25" preserveAspectRatio="xMidYMid meet">
    <title>GSI and FAIR</title>
    <g id="fair" transform="translate(64.0349,48.5407) scale(0.6395)">
    <g>
    <path fill="currentColor" d="M130.4,99.4H83.2v44H115c4.7,0,8.5,3.8,8.5,8.6c0,4.8-3.8,8.6-8.5,8.6H83.2v52.7c0,4.9-3.8,8.6-8.4,8.6
    c-4.6,0-8.4-3.8-8.4-8.6V82.1h64c4.6,0,8.4,3.8,8.4,8.6C138.8,95.4,135,99.4,130.4,99.4L130.4,99.4z"/>
    <path fill="currentColor" fill-rule="evenodd" clip-rule="evenodd" d="M358.3,211.1l-17.6-46.4c13.5-5.1,17.1-18.9,17.1-26.7v-27.1c0-22.7-18.5-28.4-27.6-28.4h-35.8
    c-4.4,0-7.8,3.6-7.8,8v123.6c0,4.4,3.3,8,7.8,8c4.2,0,7.8-3.6,7.8-8v-47.4h22.5l18.8,50.1c3.3,8.8,15,5.3,15.3-2.3v-0.6
    C358.8,213,358.6,212.1,358.3,211.1L358.3,211.1z M330.2,150.5h-28v-52h28c1.3,0,12,0.4,12,12.4v27.1
    C342.2,139.3,341.8,150.5,330.2,150.5L330.2,150.5z"/>
    <path fill="currentColor" d="M265.8,90.7c0-4.9-3.6-8.6-8-8.6c-4.4,0-7.8,3.8-7.8,8.6l0,122.7c0,4.9,3.6,8.6,8,8.6c4.4,0,7.8-3.8,7.8-8.6
    L265.8,90.7L265.8,90.7z"/>
    <path fill="currentColor" d="M233.2,211L203.3,88.5c-1-3.6-4.1-6.3-7.7-6.5c-1-0.1-2-0.1-3,0.2c-4.7,1.2-6.7,6.1-5.5,11.3l18.2,74.9l-42,0
    c-5.3,0-9.5,3.9-9.5,8.8c0,4.9,4.1,8.6,9.5,8.6l46.3,0c2.2,9.3,5.2,22.3,7.2,29.9c1.3,4.9,5.4,7.2,10.2,6.1
    C231.5,220.5,234.3,215.6,233.2,211L233.2,211z"/>
    <circle fill="#FDB342" cx="257.9" cy="47.1" r="19.8"/>
    <g>
    <path fill="#FDB342" d="M205.3,260.4C205.3,260.4,205.3,260.4,205.3,260.4C205.2,260.5,205.2,260.5,205.3,260.4L205.3,260.4z"/>
    <path fill="#FDB342" d="M230.3,37.5c-24.4,4.2-47.5,16.2-65.4,34c-23.3,23.1-36.1,53.6-36.1,85.7c0,32.1,12.4,62.3,34.9,85.2
    c4.3,4.3,8.8,8.3,13.5,11.8c4.8,3.6,9.9,6.9,15.2,9.7c2,1.1,4.4,1.4,6.7,0.7c2.2-0.7,4-2.2,5.1-4.2c0.7-1.3,1.1-2.8,1.1-4.2
    c0-3.1-1.6-6.1-4.5-7.7c-4.7-2.6-9-5.4-13-8.4c-4.1-3.1-8-6.5-11.6-10.1c-19.3-19.5-29.9-45.4-29.9-72.9c0-27.4,11-53.5,30.8-73.3
    c14.5-14.4,32.9-24.3,52.4-28.4c-0.7-2.6-1.1-5.3-1.1-8.1C228.5,43.9,229.2,40.6,230.3,37.5z"/>
    <path fill="#FDB342" d="M328.7,62.9C328.7,62.9,328.7,62.9,328.7,62.9C328.7,63,328.7,63,328.7,62.9L328.7,62.9z"/>
    <path fill="#FDB342" d="M331.3,69.2c-0.1-2.4-1.1-4.7-3-6.2c-10.7-9.5-22.3-16.2-35.5-20.8c-2.1-0.7-4.2-1.4-6.4-2
    c0.6,2.3,0.9,4.7,0.9,7.2c0,3.8-0.7,7.4-2.1,10.8c0.6,0.2,1.3,0.4,1.9,0.6c10.9,3.7,20.6,9.4,29.6,17.4c1.8,1.6,4,2.3,6.4,2.2
    c2.3-0.1,4.5-1.2,6.1-3c1.3-1.4,2.1-3.4,2.2-5.4l0-0.1L331.3,69.2L331.3,69.2z"/>
    </g>
    </g>
    </g>
    <g id="gsi" transform="translate(43.0251,207.6393) scale(0.9817)">
    <path fill="currentColor" d="M17.8,55.9c0-1.4,0.7-2.2,3.2-2.2h79.9c0.7,0.1,1.8,0.7,2,1.5c0,4.1,0,8.2,0.1,12.3H72.6h-1.4c0-2.3,0.7-7-1.6-7H50.1  c-0.7,0.3-1.4,0.9-1.7,1.6c0,10.9,0,22.9,0,32.8c0.8,1.9,2.8,1.4,4.6,1.5h16.1c0.6-0.1,1.3-0.7,1.4-1.4l-0.1-11.7  c-0.8-3-4-1.7-6.5-2H60v-5.9h43v24.3c-0.4,1-1,2.1-2,2.7l-1.9,0.5H19.4c-0.9-0.1-1.3-1.2-1.5-2l-0.1-0.9L17.8,55.9z"/>
    <path fill="currentColor" d="M127.6,89.1h32.5c0,2.7-0.6,6.9,1.6,6.9c6.1,0.1,12.5,0,18.5,0l1.6-1.9V83.3c0-0.7-0.2-1.6-1.7-1.6h-50.2  c-1.8,0-2.3-2.1-2.3-3.7V56.4c0-2.7,3.8-2.5,6.1-2.5h77.6c0.9,0.3,2.1,0.4,2.2,1.6v11.4H182c0-2.1,0.6-6.3-1.3-6.3  c-6.5,0-13.5,0-20.2,0l-0.8,0.8v13.1c0,2.2,3.7,1.6,7,1.6h43.8c2.1,0,2.9,0.3,2.9,1.7c0,7.6,0,15.2,0,22c0,1.3-0.4,2.9-1.9,3.2h-6.2  h-75c-1.3-0.2-2.9-1.3-2.9-3.1C127.5,96.4,127.6,93.2,127.6,89.1z"/>
    <path fill="currentColor" d="M233.6,96c3.6-0.2,8.5,0.9,10.2-2.2l0.2-1.9V64.5c-0.9-3.6-6.6-2.9-10.3-2.9v-7.7h31.8v49.6h-31.9  C233.6,101,233.6,98.5,233.6,96z"/>
    <path fill="currentColor" d="M302.5,96c-3.6-0.2-8.5,0.9-10.2-2.2l-0.2-1.9V64.5c0.9-3.6,6.6-2.9,10.3-2.9v-7.7h-31.8v49.6h31.9  C302.5,101,302.5,98.5,302.5,96z"/>
    <g>
    <circle fill="#FEB341" cx="268" cy="29.8" r="16.7"/>
    <path fill="#FEB341" d="M268,29.8"/>
    </g>
    <g>
    <rect x="265.5" y="53.8" fill="#FEB341" width="5.1" height="49.6"/>
    <path fill="#FEB341" d="M268,78.6"/>
    </g>
    </g>
    </svg>`;
  const kStyle = `
    #od-splash {
      --background: #ffffff; --glyph: #0c080c; --text: #6a6a6a; --track: #e4e4e4; --fill: #fdb342; --error: #c62828;
      position: fixed; inset: 0; z-index: 2; display: flex; flex-direction: column; align-items: center; justify-content: center;
      background: var(--background); color: var(--text); font: 13px system-ui, -apple-system, "Segoe UI", sans-serif;
      letter-spacing: 0.02em; transition: opacity 240ms ease-out;
    }
    @media (prefers-color-scheme: dark) {
      #od-splash { --background: #000000; --glyph: #ffffff; --text: #9a9a9a; --track: #333333; --error: #ef5350; }
    }
    #od-splash.done { opacity: 0; pointer-events: none; }
    #od-splash .logo { width: min(260px, 70vw); max-height: 40vh; color: var(--glyph); }
    #od-splash .logo > * { display: block; width: 100%; height: auto; max-height: 40vh; }
    #od-splash .bars { margin-top: 48px; display: flex; flex-direction: column; gap: 11px; }
    #od-splash .bar { width: min(260px, 70vw); height: 3px; border-radius: 1.5px; background: var(--track); overflow: hidden; }
    #od-splash .bar > span { display: block; height: 100%; width: 0%; border-radius: 1.5px; background: var(--fill); transition: width 160ms linear; }
    #od-splash .bar.indeterminate > span { width: 30%; animation: od-splash-sweep 1.2s ease-in-out infinite; }
    @keyframes od-splash-sweep { from { transform: translateX(-100%); } to { transform: translateX(340%); } }
    #od-splash .status {
      margin-top: 26px; max-width: 90vw; min-height: 1.3em; white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
      -webkit-user-select: text; user-select: text; cursor: text;
    }
    #od-splash.failed .status { color: var(--error); }
  `;

  const style = document.createElement('style');
  style.textContent = kStyle;
  document.head.append(style);

  const root = document.createElement('div');
  root.id = 'od-splash';
  root.innerHTML = '<div class="logo"></div><div class="bars"><div class="bar"><span></span></div><div class="bar"><span></span></div></div><div class="status"></div>';
  document.body.append(root);
  const logo = root.querySelector('.logo');
  const [runtimeBar, applicationBar] = root.querySelectorAll('.bar');
  const status = root.querySelector('.status');

  const logoNames = matchMedia('(prefers-color-scheme: dark)').matches ? ['app_logo_dark.svg', 'app_logo.svg'] : ['app_logo.svg'];
  const showLogo = ([name, ...others]) => {
    if (name === undefined) {
      logo.innerHTML = kDefaultLogo;
      return;
    }
    const image = new Image();
    image.alt = document.title;
    image.onload = () => logo.replaceChildren(image);
    image.onerror = () => showLogo(others);
    image.src = new URL(name, document.baseURI).href;
  };
  showLogo(logoNames);

  const setBar = (bar, fraction) => {
    bar.classList.remove('indeterminate');
    bar.firstElementChild.style.width = Math.max(0, Math.min(1, fraction)) * 100 + '%';
  };
  const setStatus = (text) => {
    status.textContent = text;
    status.title = text;
  };

  let reported = false; // the application drives the screen once it reports
  let runtimeDead = false;
  let runtimeStarted = false;
  const showError = (text) => {
    root.classList.add('failed');
    setStatus(text);
  };

  const odSplash = {
    report: (fraction, text) => {
      reported = true;
      setBar(applicationBar, fraction);
      if (!root.classList.contains('failed') && text !== undefined) setStatus(text);
    },
    fail: (text) => {
      runtimeDead = true;
      root.classList.remove('done');
      showError(text);
    },
    dismiss: () => { if (!runtimeDead) root.classList.add('done'); },
  };
  window.odSplash = odSplash;

  // a compressed response's Content-Length counts the bytes on the wire, not those streamed
  const nativeFetch = window.fetch.bind(window);
  window.fetch = async (resource, options) => {
    const response = await nativeFetch(resource, options);
    const url = resource instanceof Request ? resource.url : String(resource);
    if (runtimeStarted || !response.ok || !response.body || !/\.wasm(\?|$)/.test(url)) return response;
    const written = Number(document.querySelector('meta[name="od-wasm-bytes"]')?.content);
    const encoding = response.headers.get('content-encoding') ?? 'identity';
    const total = written > 0 ? written : encoding === 'identity' ? Number(response.headers.get('content-length')) : 0;
    if (!(total > 0)) runtimeBar.classList.add('indeterminate');
    let received = 0;
    const counted = response.body.pipeThrough(new TransformStream({
      transform: (chunk, controller) => {
        received += chunk.byteLength;
        if (total > 0) setBar(runtimeBar, received / total);
        controller.enqueue(chunk);
      },
      flush: () => setBar(runtimeBar, 1),
    }));
    return new Response(counted, { status: response.status, statusText: response.statusText, headers: response.headers });
  };

  const module = (window.Module ??= {});
  module.postRun = [].concat(module.postRun ?? [], () => {
    runtimeStarted = true;
    setBar(runtimeBar, 1);
    if (!reported) odSplash.dismiss();
  });
  const onAbort = module.onAbort;
  module.onAbort = (what) => {
    onAbort?.(what);
    odSplash.fail('failed: ' + what);
  };
  window.addEventListener('error', (event) => {
    if (!root.classList.contains('done')) showError('failed: ' + (event.message || event.error));
  });
  window.addEventListener('unhandledrejection', (event) => {
    if (!root.classList.contains('done')) showError('failed: ' + (event.reason?.message ?? event.reason));
  });

  status.addEventListener('click', () => window.getSelection()?.selectAllChildren(status));
  document.addEventListener('keydown', (event) => {
    const copy = (event.ctrlKey || event.metaKey) && event.key === 'c';
    if (copy && !root.classList.contains('done') && !window.getSelection()?.toString()) {
      navigator.clipboard?.writeText(status.textContent).catch(() => {});
    }
  });

  setStatus('loading the application');
})();
