/* Anmeldeseite: Passwort zeigen/verbergen und Doppelklick auf «Anmelden» verhindern. Kein Fremdskript, keine Inline-Skripte. */
(function () {
  'use strict';
  var pw = document.getElementById('pw'), show = document.getElementById('show'), form = document.querySelector('form');
  if (show && pw) {
    show.addEventListener('click', function () {
      var hidden = pw.type === 'password';
      pw.type = hidden ? 'text' : 'password';
      show.textContent = hidden ? 'Verbergen' : 'Zeigen';
      show.setAttribute('aria-pressed', hidden ? 'true' : 'false');
      show.setAttribute('aria-label', hidden ? 'Passwort verbergen' : 'Passwort anzeigen');
      pw.focus();
    });
  }
  if (form) {
    form.addEventListener('submit', function () {
      var b = form.querySelector('button[type=submit]');
      if (b) { b.disabled = true; b.textContent = 'Anmelden …'; }
    });
  }
  // Bei Fehlermeldung ins Passwortfeld springen
  if (document.querySelector('.err') && pw) { pw.value = ''; pw.focus(); }
  // Zurück-Navigation (Seite aus dem Cache): Knopf wieder freigeben
  window.addEventListener('pageshow', function () {
    var b = form && form.querySelector('button[type=submit]');
    if (b) { b.disabled = false; b.textContent = 'Anmelden'; }
  });
})();
