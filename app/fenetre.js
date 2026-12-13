// Fenêtre sans cadre : barre de titre, coins arrondis et ombre dessinés par l'application
const { BrowserWindow, ipcMain, screen } = require('electron');
const path = require('path');

exports.creerFenetre = (width, height, preload) => {
  const win = new BrowserWindow({
    width, height, frame: false, transparent: true, hasShadow: false, resizable: false,
    maximizable: false, backgroundColor: '#00000000', icon: path.join(__dirname, 'icones/coffre-256.png'), webPreferences: { preload },
  });
  let avant = null;   // taille d'origine quand la fenêtre est agrandie
  const agrandir = () => {
    win.setResizable(true);
    const max = !avant;
    if (max) { avant = win.getBounds(); win.setBounds(screen.getDisplayMatching(avant).workArea); }
    else { win.setBounds(avant); avant = null; }
    win.setResizable(false);
    win.webContents.send('agrandie', max);
  };
  ipcMain.on('fenetre', (e, action) => {
    if (e.sender !== win.webContents) return;
    if (action === 'reduire') win.minimize();
    if (action === 'agrandir') agrandir();
    if (action === 'fermer') win.close();
  });
  return win;
};
