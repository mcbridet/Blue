(() => {
  // Windowshade: the collapse box, or a double-click on the title bar, rolls a window up
  for (const win of document.querySelectorAll('.window')) {
    const button = win.querySelector('.shade');
    const content = win.querySelector('.window-content');
    if (!button || !content) continue;
    const toggle = () => {
      const open = button.getAttribute('aria-expanded') === 'true';
      button.setAttribute('aria-expanded', String(!open));
      button.setAttribute('aria-label', open ? 'Expand window' : 'Collapse window');
      content.hidden = open;
      win.classList.toggle('collapsed', open);
    };
    button.addEventListener('click', toggle);
    win.querySelector('.titlebar').addEventListener('dblclick', (e) => {
      if (e.target !== button) toggle();
    });
  }
})();
