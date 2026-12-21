// Inserted at document creation in a private profile. Only the local SDK
// frame can exchange state with the host. No file paths come back from JS.
(() => {
  const config = __LYRA_CONFIG__;
  if (![config.entry, config.frame].includes(location.href.split('?')[0])) return;

  window.RendererProcessVariable = {
    theme: {id: 'theme-light', type: 'light', system: 'disabled'},
    localthemes: {}
  };
  const open = XMLHttpRequest.prototype.open;
  XMLHttpRequest.prototype.open = function(method, url, ...args) {
    if (String(url).startsWith('ascdesktop://fonts/')) {
      const path = url.slice('ascdesktop://fonts/'.length);
      url = 'file:///' + path.replace(/^\//, '');
    }
    return open.call(this, method, url, ...args);
  };

  let state = 'loading', dirty = false, changes = [], pending = null;
  let valid = true, lastState = '', started = false;
  // A bundled RequireJS module may fail before the SDK starts opening.
  // Once the binary is requested, never restart the editing session.
  window.addEventListener('error', event => {
    if (!started && event.error && state === 'loading') state = 'startupError';
  });
  const api = () => window.Asc?.editor || window.editor;
  window.lyraOffice = {
    read() {
      const key = state + dirty;
      if (lastState === key && !pending) return null;
      lastState = key;
      const result = {state, dirty, save: pending};
      pending = null;
      return JSON.stringify(result);
    },
    finish(code) {
      window.DesktopOfflineAppDocumentEndSave(code);
      state = 'ready';
      if (code) dirty = true;
    }
  };

  window.AscDesktopEditor = {
    CreateEditorApi() {}, OnSave() {}, SpellCheck() {}, SetDocumentName() {},
    LocalFileRecents() {}, execCommand() {}, onDocumentContentReady() {},
    GetEditorType: () => 0,
    isSupportBinaryFontsSprite: false,
    GetInstallPlugins: () => JSON.stringify([{url:'',pluginsData:[]},{url:'',pluginsData:[]}]),
    IsLocalFile: () => true,
    GetFontThumbnailHeight: () => 28,
    LocalFileGetSaved: () => true,
    CheckUserId: () => 'lyra',
    LocalFileGetOpenChangesCount: () => 0,
    LocalFileGetSourcePath: () => config.source,
    onDocumentModifiedChanged(value) { dirty = !!value; },
    LocalStartOpen() {
      if (started || state !== 'loading') return;
      started = true;
      setTimeout(() => {
        api().asc_registerCallback('asc_onDocumentContentReady', () => { state = 'ready'; });
        api().asc_registerCallback('asc_onError', (_, level) => {
          if (level < 0 && state === 'loading') state = 'failed';
        });
        const xhr = new XMLHttpRequest();
        xhr.open('GET', config.binary);
        xhr.responseType = 'arraybuffer';
        xhr.onerror = () => { state = 'failed'; };
        xhr.onload = () => {
          const buffer = xhr.response;
          if (!buffer?.byteLength) { state = 'failed'; return; }
          this.GetOpenedFile = () => buffer;
          try {
            window.DesktopOfflineAppDocumentEndLoad(config.folder, 'binary_content://lyra', buffer.byteLength);
          } catch (error) {
            state = 'failed';
            console.error(error);
          } finally { delete this.GetOpenedFile; }
        };
        xhr.send();
      }, 0);
    },
    LocalFileSaveChanges(data, index, count) {
      const batch = Array.isArray(data) ? data : count ? data.split('","') : [];
      index ??= 0;
      if (!Number.isInteger(index) || index < 0 || index > changes.length ||
          batch.length !== count) { valid = false; return; }
      // A save after undo can replace a suffix of the previous journal.
      changes = changes.slice(0,index).concat(batch);
    },
    LocalFileSave(options, password, info, format) {
      if (state !== 'ready') return;
      state = 'saving';
      pending = {changes, valid: valid && !password && (!format || format === config.format)
                   && !String(options).includes('saveas=true')};
    }
  };
})();
