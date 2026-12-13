// Bouton « œil » : affiche ou masque le code
const OEIL = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"><path d="M2 12s3.5-7 10-7 10 7 10 7-3.5 7-10 7S2 12 2 12z"/><circle cx="12" cy="12" r="3"/>';
function brancherOeil(bouton, changer) {
  let vu = false;
  const rendre = () => {
    bouton.innerHTML = OEIL + (vu ? '<path d="M4 4l16 16"/>' : '') + '</svg>';
    bouton.setAttribute('aria-pressed', vu);
    bouton.setAttribute('aria-label', vu ? 'Masquer le code' : 'Afficher le code');
    changer(vu);
  };
  bouton.onclick = () => { vu = !vu; rendre(); };
  bouton.innerHTML = OEIL + '</svg>';
  return { masquer: () => { vu = false; rendre(); } };
}
