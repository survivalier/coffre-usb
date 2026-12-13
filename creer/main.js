const { creerFenetre } = require('../app/fenetre');
const { app, ipcMain, dialog } = require('electron');
const { spawn } = require('child_process');
const path = require('path');
const outil = path.join(__dirname, '../bin/coffre-creer');
const lanceur = path.join(__dirname, '../app/dist/Coffre');
let win, occupe = false;

function root(args, entree, surTexte) {
  return new Promise((fin) => {
    const p = spawn('pkexec', [outil, ...args]);
    let tout = '';
    p.stdout.on('data', (d) => { tout += d; if (surTexte) surTexte(String(d).trim()); });
    p.stderr.pipe(process.stderr, { end: false });        // journal dans le terminal
    p.stdin.on('error', () => {});
    p.stdin.end(entree);
    p.on('error', (e) => fin({ code: 1, tout: e.message }));
    p.on('close', (code) => fin({ code, tout }));
  });
}

app.whenReady().then(() => {
  win = creerFenetre(504, 660, path.join(__dirname, 'preload.js'));
  win.loadFile(path.join(__dirname, 'index.html'));
  win.on('close', (e) => { if (occupe) e.preventDefault(); });
  ipcMain.handle('lister', async () => (await root(['lister'], '')).tout.split('\n').filter((l) => l.includes('\t')));
  ipcMain.handle('creer', async (_e, { disque, code, complet }) => {
    const r = await dialog.showMessageBox(win, { type: 'warning', buttons: ['Annuler', 'Tout effacer'],
      defaultId: 0, cancelId: 0, message: `Toutes les données de ${disque} seront perdues.` });
    if (r.response !== 1) return '';
    occupe = true;
    const res = await root(['creer', disque, lanceur, complet ? '1' : '0'], code + '\n',
      (t) => t.split('\n').forEach((l) => {
      const m = l.match(/^(\d+)\|(.*)$/);
      if (m) win.webContents.send('etape', { pct: Number(m[1]), texte: m[2] });
    }));
    occupe = false;
    return res.code === 0 ? 'Clé prête. Vous pouvez la retirer.' : res.tout.trim().split('\n').pop() || 'Autorisation refusée.';
  });
});
app.on('window-all-closed', () => app.quit());
