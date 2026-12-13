const { creerFenetre } = require('./fenetre');
const { app, ipcMain, Tray, Menu, nativeImage } = require('electron');
const { spawn, execFileSync } = require('child_process');
const fs = require('fs'), path = require('path'), readline = require('readline');

// les programmes du PC ne doivent pas charger nos bibliothèques
const envSysteme = () => { const e = { ...process.env }; delete e.LD_LIBRARY_PATH; return e; };

let win, demon, tray, ouvert = false, dernier = { etat: 'attente' };
const envoyer = (m) => { dernier = m; if (win && !win.isDestroyed()) win.webContents.send('etat', m); };

// Zone de notification : la fenêtre disparaît du dock/de la barre des tâches, une icône reste dans le tray
function afficherFenetre() {
  if (tray) { tray.destroy(); tray = null; }
  if (!win || win.isDestroyed()) return;
  win.setSkipTaskbar(false);
  win.show(); win.focus();
}
function reduireDansLeTray() {
  if (!ouvert || tray || !win || win.isDestroyed()) return;
  tray = new Tray(nativeImage.createFromPath(path.join(__dirname, 'icones/coffre-32.png')));
  tray.setToolTip('Coffre : ouvert');
  tray.setContextMenu(Menu.buildFromTemplate([
    { label: 'Afficher le coffre', click: afficherFenetre },
    { label: 'Éjecter le coffre', click: () => dire('EJECTER') },
  ]));
  tray.on('click', afficherFenetre);
  win.setSkipTaskbar(true);
  win.hide();
}

function lancerDemon() {
  try {
    const source = process.env.APPIMAGE || process.execPath;
    const p1 = execFileSync('findmnt', ['-no', 'SOURCE', '--target', source], { env: envSysteme() }).toString().trim();
    const bin = fs.readFileSync(path.join(__dirname, 'root.tar.gz'));
    // copié depuis la mémoire vers un dossier créé par root, puis exécuté
    const script = 'd=$(mktemp -d /var/tmp/coffre.XXXXXX) && head -c "$1" | tar -xz --no-same-owner -C "$d" && exec "$d/demon" "$2"';
    demon = spawn('pkexec', ['/bin/sh', '-c', script, 'coffre', String(bin.length), p1], { cwd: '/', stdio: ['pipe', 'pipe', 'inherit'] });
    demon.stdin.write(bin);
  } catch (e) {
    return envoyer({ etat: 'erreur', msg: e.message });
  }
  demon.stdin.on('error', () => {});
  readline.createInterface({ input: demon.stdout }).on('line', (l) => {
    const i = l.indexOf(' ');
    const etat = i < 0 ? l : l.slice(0, i), reste = i < 0 ? '' : l.slice(i + 1);
    const m = { etat, msg: reste, chemin: reste };
    if (m.etat === 'ouvert') {
      ouvert = true;
      const ouvrir = () => spawn('xdg-open', [m.chemin], { env: envSysteme(), stdio: 'ignore' }).on('error', () => {});
      // GNOME, Nemo, Caja, Thunar : icône personnalisée du dossier (gio absent ou refus : on ouvre quand même)
      const g = spawn('gio', ['set', '-t', 'string', m.chemin, 'metadata::custom-icon', 'file://' + m.chemin + '/.VolumeIcon.png'], { env: envSysteme(), stdio: 'ignore' });
      g.on('error', ouvrir).on('close', ouvrir);
    }
    if (m.etat === 'ferme' && ouvert) return app.quit();
    if (m.etat !== 'ferme') envoyer(m);
  });
  demon.on('close', (c) => {
    if (ouvert) app.quit();
    else if (dernier.etat !== 'erreur') envoyer({ etat: 'erreur', msg: c === 126 || c === 127 ? 'Autorisation administrateur refusée.' : 'Le daemon s’est arrêté.' });
  });
}

const dire = (l) => demon && demon.stdin.writable && demon.stdin.write(l + '\n');

if (!app.requestSingleInstanceLock()) app.quit();
else {
  app.on('second-instance', afficherFenetre);
  app.whenReady().then(() => {
    win = creerFenetre(364, 640, path.join(__dirname, 'preload.js'));
    win.loadFile('index.html');
    win.webContents.once('did-finish-load', lancerDemon);
    ipcMain.on('ouvrir', (_e, code) => /^\d{1,32}$/.test(code) && dire('OUVRIR ' + code));
    ipcMain.on('ejecter', () => dire('EJECTER'));
    ipcMain.on('reduire-notif', (e) => e.sender === win.webContents && reduireDansLeTray());
  });
}
app.on('window-all-closed', () => { if (demon) demon.stdin.end(); app.quit(); });
