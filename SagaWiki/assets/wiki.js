// SagaWiki reader: page list, search, contents and light or dark theme.
// Every page travels in index.html (#wiki-data), so this works offline.
(() => {
  "use strict";

  const dataElement = document.getElementById("wiki-data");
  if (!dataElement) return;

  const data = JSON.parse(dataElement.textContent);
  const pages = data.pages;
  const byId = new Map(pages.map((page) => [page.id, page]));
  const main = document.getElementById("wiki-main");
  const nav = document.getElementById("wiki-nav");
  const search = document.getElementById("wiki-search");
  const sidebar = document.getElementById("wiki-sidebar");
  const navToggle = document.getElementById("nav-toggle");
  const themeToggle = document.getElementById("theme-toggle");
  const root = document.documentElement;

  const escapeHtml = (value) => String(value)
    .replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;").replaceAll("'", "&#039;");

  const plainText = (value) => {
    const holder = document.createElement("div");
    holder.innerHTML = value;
    return holder.textContent || "";
  };

  pages.forEach((page) => {
    page.text = plainText(page.html).replace(/\s+/g, " ");
    page.haystack = [page.title, page.summary, page.section, ...page.tags, page.text].join(" ").toLocaleLowerCase();
  });

  // Theme: follow the system until the reader picks one.
  const systemDark = window.matchMedia("(prefers-color-scheme: dark)");
  const isDark = () => (root.dataset.theme || (systemDark.matches ? "dark" : "light")) === "dark";
  const labelTheme = () => { themeToggle.textContent = isDark() ? "Light" : "Dark"; };
  themeToggle.addEventListener("click", () => {
    root.dataset.theme = isDark() ? "light" : "dark";
    try { localStorage.setItem("saga-theme", root.dataset.theme); } catch (error) { /* private mode */ }
    labelTheme();
  });
  systemDark.addEventListener("change", labelTheme);
  labelTheme();

  // A small highlighter for C# and JSON in the Saga code colours.
  const KEYWORDS = new Set(("abstract as base bool break byte case catch char checked class const continue decimal default delegate do double else enum event explicit extern false finally fixed float for foreach goto if implicit in int interface internal is lock long namespace new null object operator out override params private protected public readonly ref return sbyte sealed short sizeof static string struct switch this throw true try typeof uint ulong unchecked unsafe ushort using var virtual void volatile while get set init record async await yield nameof when").split(" "));
  const highlight = (code, language) => {
    const source = code.textContent;
    const json = language === "json";
    const pattern = json
      ? /("(?:\\.|[^"\\])*")(\s*:)?|(-?\b\d+(?:\.\d+)?(?:[eE][+-]?\d+)?\b)|\b(true|false|null)\b/g
      : /(\/\/[^\n]*|\/\*[\s\S]*?\*\/)|(@?"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])')|(\b\d+(?:\.\d+)?[fFdDmMuUlL]?\b)|(\[[A-Z][A-Za-z.]*(?=[\](]))|([A-Za-z_][A-Za-z0-9_]*)(?=\s*\()|([A-Za-z_][A-Za-z0-9_]*)/g;
    let html = "";
    let cursor = 0;
    for (const match of source.matchAll(pattern)) {
      html += escapeHtml(source.slice(cursor, match.index));
      const text = escapeHtml(match[0]);
      let kind = "";
      if (json) {
        if (match[1]) kind = match[2] ? "f" : "s";
        else if (match[3]) kind = "n";
        else kind = "k";
        html += match[2] ? `<span class="tok-f">${escapeHtml(match[1])}</span>${escapeHtml(match[2])}` : `<span class="tok-${kind}">${text}</span>`;
      } else {
        if (match[1]) kind = "c";
        else if (match[2]) kind = "s";
        else if (match[3]) kind = "n";
        else if (match[4]) kind = "t";
        else if (match[5]) kind = KEYWORDS.has(match[5]) ? "k" : "f";
        else if (match[6]) kind = KEYWORDS.has(match[6]) ? "k" : (/^[A-Z]/.test(match[6]) ? "t" : "");
        html += kind ? `<span class="tok-${kind}">${text}</span>` : text;
      }
      cursor = match.index + match[0].length;
    }
    code.innerHTML = html + escapeHtml(source.slice(cursor));
  };
  const decorate = (container) => {
    container.querySelectorAll("pre code").forEach((code) => {
      const language = (code.className.match(/language-([\w#+-]+)/) || [])[1] || "";
      if (["csharp", "cs", "c#", "json"].includes(language)) highlight(code, language === "json" ? "json" : "csharp");
    });
  };

  const route = () => {
    const raw = decodeURIComponent(location.hash.replace(/^#/, ""));
    const [id, heading = ""] = raw.split("/", 2);
    return { id, heading };
  };

  const renderNav = (activeId = "") => {
    nav.innerHTML = data.sections.map((section) => {
      const links = pages.filter((page) => page.section === section);
      return `<section class="nav-section"><h2>${escapeHtml(section)}</h2>${links.map((page) =>
        `<a href="#${encodeURIComponent(page.id)}"${page.id === activeId ? ' class="active" aria-current="page"' : ""}>${escapeHtml(page.title)}</a>`
      ).join("")}</section>`;
    }).join("");
  };

  const renderHome = () => {
    document.title = "SagaWiki";
    const featured = (data.featured || []).map((id) => byId.get(id)).filter(Boolean);
    main.innerHTML = `<div class="home">
      <header class="hero">
        <p class="kicker">Saga Engine documentation</p>
        <h1>Make the game.<br>Keep the server.</h1>
        <p class="lead">Saga is an open-source engine for co-op and multiplayer games in 2D and 3D. Build with Visual Blocks and C#, try two players on one machine, and ship your game with its own server.</p>
        <div class="hero-actions">
          <a class="button primary" href="#getting-started">Make your first game</a>
          <a class="button" href="#building-from-source">Build from source</a>
        </div>
      </header>
      <div class="tiles">${featured.map((page) => `<a class="tile" href="#${encodeURIComponent(page.id)}">
        <p class="kicker">${escapeHtml(page.section)}</p><strong>${escapeHtml(page.title)}</strong><span>${escapeHtml(page.summary)}</span></a>`).join("")}</div>
      <div class="home-sections">${data.sections.map((section) => {
        const list = pages.filter((page) => page.section === section);
        return `<section class="home-section"><h2>${escapeHtml(section)}</h2><ul>${list.map((page) =>
          `<li><a href="#${encodeURIComponent(page.id)}">${escapeHtml(page.title)}<span>${escapeHtml(page.summary)}</span></a></li>`).join("")}</ul></section>`;
      }).join("")}</div>
    </div>`;
  };

  const snippet = (page, words) => {
    const lower = page.text.toLocaleLowerCase();
    const at = Math.max(0, ...words.map((word) => lower.indexOf(word)));
    const start = Math.max(0, at - 60);
    let text = escapeHtml((start ? "…" : "") + page.text.slice(start, start + 180) + "…");
    words.forEach((word) => {
      if (word.length > 1) text = text.replace(new RegExp(word.replace(/[.*+?^${}()|[\]\\]/g, "\\$&"), "gi"), (hit) => `<mark>${hit}</mark>`);
    });
    return text;
  };

  const renderResults = (query) => {
    const words = query.toLocaleLowerCase().split(/\s+/).filter(Boolean);
    const scored = pages
      .filter((page) => words.every((word) => page.haystack.includes(word)))
      .map((page) => ({
        page,
        score: words.reduce((sum, word) => sum
          + (page.title.toLocaleLowerCase().includes(word) ? 10 : 0)
          + (page.tags.join(" ").toLocaleLowerCase().includes(word) ? 5 : 0)
          + (page.summary.toLocaleLowerCase().includes(word) ? 3 : 0), 0),
      }))
      .sort((a, b) => b.score - a.score);
    document.title = `Search: ${query} · SagaWiki`;
    main.innerHTML = `<div class="results"><p class="kicker">Search</p><h1>${scored.length ? `${scored.length} page${scored.length === 1 ? "" : "s"} for “${escapeHtml(query)}”` : `Nothing found for “${escapeHtml(query)}”`}</h1>
      ${scored.map(({ page }) => `<a class="result" href="#${encodeURIComponent(page.id)}"><strong>${escapeHtml(page.title)}</strong><span>${snippet(page, words)}</span></a>`).join("")}
    </div>`;
  };

  let tocObserver = null;
  const renderArticle = (page, heading) => {
    document.title = `${page.title} · SagaWiki`;
    const index = pages.indexOf(page);
    const previous = pages[index - 1];
    const next = pages[index + 1];
    const toc = page.toc.length
      ? `<aside class="toc" aria-label="On this page"><h2>On this page</h2>${page.toc.map((item) => `<a data-level="${item.level}" data-slug="${escapeHtml(item.slug)}" href="#${encodeURIComponent(page.id)}/${encodeURIComponent(item.slug)}">${escapeHtml(item.title)}</a>`).join("")}</aside>`
      : "<span></span>";
    const pager = `<nav class="pager" aria-label="Next and previous pages">${previous
      ? `<a href="#${encodeURIComponent(previous.id)}"><small>Previous</small><strong>${escapeHtml(previous.title)}</strong></a>` : "<span></span>"}${next
      ? `<a href="#${encodeURIComponent(next.id)}"><small>Next</small><strong>${escapeHtml(next.title)}</strong></a>` : ""}</nav>`;
    main.innerHTML = `<div class="article-layout">
      <article>
        <header class="article-header">
          <p class="kicker">${escapeHtml(page.section)}</p>
          <h1>${escapeHtml(page.title)}</h1>
          <p class="article-summary">${escapeHtml(page.summary)}</p>
        </header>
        <div class="article-body">${page.html}</div>
        ${pager}
        <footer class="article-footer">
          <a class="edit" href="${escapeHtml(data.repository)}/edit/main/SagaWiki/${escapeHtml(page.source)}" rel="noopener">Edit this page on GitHub</a>
          <a href="${escapeHtml(page.source)}">Markdown</a>
        </footer>
      </article>
      ${toc}
    </div>`;

    // Links in a page that point at another heading of the wiki stay in it.
    main.querySelectorAll('.article-body h2[id], .article-body h3[id], .article-body h4[id]').forEach((element) => {
      element.dataset.slug = element.id;
    });
    decorate(main);

    if (tocObserver) tocObserver.disconnect();
    const links = new Map([...main.querySelectorAll(".toc a")].map((link) => [link.dataset.slug, link]));
    if (links.size && "IntersectionObserver" in window) {
      tocObserver = new IntersectionObserver((entries) => {
        entries.forEach((entry) => {
          if (!entry.isIntersecting) return;
          links.forEach((link) => link.classList.remove("current"));
          links.get(entry.target.id)?.classList.add("current");
        });
      }, { rootMargin: "-70px 0px -70% 0px" });
      main.querySelectorAll(".article-body h2[id], .article-body h3[id]").forEach((element) => tocObserver.observe(element));
    }

    if (heading) requestAnimationFrame(() => document.getElementById(heading)?.scrollIntoView());
    else window.scrollTo(0, 0);
  };

  const render = () => {
    const query = search.value.trim();
    const current = route();
    const page = byId.get(current.id);
    renderNav(page?.id || "");
    if (query && !page) renderResults(query);
    else if (page) renderArticle(page, current.heading);
    else renderHome();
    sidebar.classList.remove("open");
    navToggle.setAttribute("aria-expanded", "false");
  };

  search.addEventListener("input", () => {
    if (route().id) history.replaceState(null, "", location.pathname + location.search);
    render();
  });
  search.addEventListener("keydown", (event) => {
    if (event.key === "Enter") {
      const first = main.querySelector(".result");
      if (first) { search.value = ""; location.hash = first.getAttribute("href"); }
    }
  });
  window.addEventListener("hashchange", () => {
    if (route().id) search.value = "";
    render();
  });
  navToggle.addEventListener("click", () => {
    const open = sidebar.classList.toggle("open");
    navToggle.setAttribute("aria-expanded", String(open));
  });
  document.addEventListener("keydown", (event) => {
    const typing = ["INPUT", "TEXTAREA"].includes(document.activeElement?.tagName);
    if (event.key === "/" && !typing) {
      event.preventDefault();
      search.focus();
    }
    if (event.key === "Escape") {
      if (document.activeElement === search && search.value) { search.value = ""; render(); }
      search.blur();
      sidebar.classList.remove("open");
      navToggle.setAttribute("aria-expanded", "false");
    }
  });

  render();
})();
