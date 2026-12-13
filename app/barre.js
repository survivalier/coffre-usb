(() => {
  const base = document.currentScript.src;
  const style = document.createElement('style');
  style.textContent = `
  :root{color-scheme:light}
  html,body{margin:0;padding:0;height:100%;overflow:hidden;background:transparent;color:#3a3a35;font-family:Poppins,"Cantarell","Ubuntu",sans-serif}
  #cadre{position:absolute;inset:12px;display:flex;flex-direction:column;background:#fcfcfc;border:1px solid #d6d6d6;border-radius:10px;overflow:hidden;box-shadow:0 3px 10px rgba(0,0,0,.28)}
  .agrandie #cadre{inset:0;border:0;border-radius:0}
  #barre{display:flex;align-items:center;height:34px;flex:none;border-bottom:1px solid #eee;-webkit-app-region:drag;user-select:none;font-size:13px}
  #barre span{flex:1;display:flex;align-items:center;gap:8px;text-align:left;padding-left:12px}
  #barre span img{width:18px;height:18px;-webkit-user-drag:none}
  #barre button{-webkit-app-region:no-drag;width:44px;height:34px;margin:0;padding:0;border:0;border-radius:0;background:none;box-shadow:none;transform:none;color:#222;font:16px sans-serif;cursor:pointer}
  #barre button:hover{background:#e8e8e8}
  #barre #fermer:hover{background:#e5484d;color:#fff}
  #contenu{flex:1;overflow:auto;padding:22px}
  #contenu>*{max-width:420px;margin-left:auto;margin-right:auto}
  #ecran{background:#f0f0f0;border:1px solid #e2e2e2;color:#3a3a35;border-radius:10px}
  #touches button{background:#f0f0f0;color:#222;box-shadow:none;border-radius:33px}
  #touches button:active{background:#ddd;transform:none}
  #notif{background:#f0f0f0;color:#222;box-shadow:none;border-radius:20px;height:48px;font-size:15px;font-weight:500}
  #notif:hover{background:#e4e4e4}
  #touches button.ok,#ejecter,#go{background:#000;color:#fff;box-shadow:none;border-radius:20px}
  select,input[inputmode],#maj{background:#fff;border:1px solid #ddd;color:#3a3a35}`;
  document.head.append(style);

  const cadre = document.createElement('div'), barre = document.createElement('header'), contenu = document.createElement('main');
  cadre.id = 'cadre'; barre.id = 'barre'; contenu.id = 'contenu';
  const titre = document.createElement('span');
  const logo = document.createElement('img');
  logo.src = new URL('icones/coffre-48.png', base).href; logo.alt = '';
  titre.append(logo, document.title);
  barre.append(titre);
  for (const [id, signe, nom] of [['reduire', '—', 'Réduire'], ['agrandir', '□', 'Agrandir'], ['fermer', '✕', 'Fermer']]) {
    const b = document.createElement('button');
    b.id = id; b.textContent = signe; b.title = nom; b.setAttribute('aria-label', nom);
    b.onclick = () => { b.blur(); window.fenetre.action(id); };
    barre.append(b);
  }
  contenu.append(...document.body.childNodes);
  cadre.append(barre, contenu);
  document.body.append(cadre);
  window.fenetre.surAgrandie((v) => document.documentElement.classList.toggle('agrandie', v));
})();
