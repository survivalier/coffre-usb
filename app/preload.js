const { contextBridge, ipcRenderer } = require('electron');
contextBridge.exposeInMainWorld('coffre', {
  ouvrir: (c) => ipcRenderer.send('ouvrir', c),
  ejecter: () => ipcRenderer.send('ejecter'),
  reduire: () => ipcRenderer.send('reduire-notif'),
  surEtat: (f) => ipcRenderer.on('etat', (_e, m) => f(m)),
});
contextBridge.exposeInMainWorld('fenetre', {
  action: (a) => ipcRenderer.send('fenetre', a),
  surAgrandie: (f) => ipcRenderer.on('agrandie', (_e, v) => f(v)),
});
