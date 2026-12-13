const { contextBridge, ipcRenderer } = require('electron');
contextBridge.exposeInMainWorld('cle', {
  lister: () => ipcRenderer.invoke('lister'),
  creer: (o) => ipcRenderer.invoke('creer', o),
  surEtape: (f) => ipcRenderer.on('etape', (_e, t) => f(t)),
});
contextBridge.exposeInMainWorld('fenetre', {
  action: (a) => ipcRenderer.send('fenetre', a),
  surAgrandie: (f) => ipcRenderer.on('agrandie', (_e, v) => f(v)),
});
