// Дашборд EduTrek: часы, список меток и живой график сглаженного RSSI.
// Данные — только через публичный API /api/v1, разметка — из фрагментов
// /admin/*, которые подставляет HTMX.
(function () {
  'use strict';

  // --- часы в шапке -------------------------------------------------------
  var clock = document.getElementById('clock');
  function tick() {
    if (clock) clock.textContent = new Date().toLocaleTimeString('ru-RU');
  }
  tick();
  setInterval(tick, 1000);

  // --- график -------------------------------------------------------------
  var svg = document.getElementById('chart');
  var empty = document.getElementById('chartEmpty');
  var select = document.getElementById('chartTag');

  var W = 600, H = 190, L = 34, R = 8, T = 12, B = 22;
  var LO = -95, HI = -35;
  var WINDOW_S = 600;
  var BUCKET_S = 10;

  function y(value) {
    return T + (HI - value) / (HI - LO) * (H - T - B);
  }

  function hhmm(ms) {
    return new Date(ms).toLocaleTimeString('ru-RU', { hour: '2-digit', minute: '2-digit' });
  }

  function render(points) {
    if (!points || points.length === 0) {
      svg.innerHTML = '';
      empty.hidden = false;
      return;
    }
    empty.hidden = true;

    var x0 = points[0].t_ms;
    var x1 = points[points.length - 1].t_ms;
    function x(t) {
      return x1 === x0 ? L + (W - L - R) / 2 : L + (t - x0) / (x1 - x0) * (W - L - R);
    }

    var line = '';
    for (var i = 0; i < points.length; i++) {
      line += (i ? 'L' : 'M') + x(points[i].t_ms).toFixed(1) + ' ' +
              y(points[i].smoothed_avg).toFixed(1);
    }
    var area = line + 'L' + x(x1).toFixed(1) + ' ' + (H - B) +
               'L' + x(x0).toFixed(1) + ' ' + (H - B) + 'Z';

    var grid = '';
    [-80, -60, -40].forEach(function (value) {
      var gy = y(value).toFixed(1);
      grid += '<line x1="' + L + '" y1="' + gy + '" x2="' + (W - R) + '" y2="' + gy +
              '" stroke="currentColor" stroke-opacity=".12" stroke-dasharray="3 4"/>' +
              '<text x="' + (L - 6) + '" y="' + (parseFloat(gy) + 3) +
              '" font-size="10" text-anchor="end" fill="currentColor" fill-opacity=".55">' +
              value + '</text>';
    });

    var labels =
      '<text x="' + L + '" y="' + (H - 6) + '" font-size="10" fill="currentColor" ' +
      'fill-opacity=".55">' + hhmm(x0) + '</text>' +
      '<text x="' + (W - R) + '" y="' + (H - 6) + '" font-size="10" text-anchor="end" ' +
      'fill="currentColor" fill-opacity=".55">' + hhmm(x1) + '</text>';

    var last = points[points.length - 1];

    svg.innerHTML = grid + labels +
      '<path d="' + area + '" fill="currentColor" fill-opacity=".08"/>' +
      '<path d="' + line + '" fill="none" stroke="currentColor" stroke-width="2" ' +
      'stroke-linejoin="round"/>' +
      '<circle cx="' + x(last.t_ms) + '" cy="' + y(last.smoothed_avg) +
      '" r="3.5" fill="currentColor"/>' +
      '<text x="' + (W - R) + '" y="' + (T + 10) + '" font-size="12" text-anchor="end" ' +
      'fill="currentColor">' + Math.round(last.smoothed_avg) + ' дБм</text>';
  }

  function draw() {
    if (!select || !select.value) {
      svg.innerHTML = '';
      empty.hidden = false;
      empty.textContent = 'нет меток';
      return;
    }
    var url = '/api/v1/series?tag_id=' + encodeURIComponent(select.value) +
              '&bucket_s=' + BUCKET_S + '&window_s=' + WINDOW_S;
    fetch(url)
      .then(function (response) { return response.json(); })
      .then(function (data) {
        empty.textContent = 'нет данных за окно';
        render(data.items || []);
      })
      .catch(function () {
        svg.innerHTML = '';
        empty.hidden = false;
        empty.textContent = 'сервер недоступен';
      });
  }

  // --- список меток -------------------------------------------------------
  function loadTags() {
    fetch('/api/v1/tags')
      .then(function (response) { return response.json(); })
      .then(function (data) {
        var items = data.items || [];
        var previous = select.value;
        select.textContent = '';
        items.forEach(function (tag) {
          var option = document.createElement('option');
          option.value = tag.tag_id;
          option.textContent = tag.tag_id + (tag.user_name ? ' · ' + tag.user_name : '');
          select.appendChild(option);
        });
        if (items.some(function (tag) { return tag.tag_id === previous; })) {
          select.value = previous;
        }
        draw();
      })
      .catch(function () { /* сервер ещё не отвечает — повторим позже */ });
  }

  if (select) {
    select.addEventListener('change', draw);
    loadTags();
    setInterval(loadTags, 30000);
    setInterval(draw, 5000);
  }
})();
