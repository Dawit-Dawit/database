(function () {
  async function api(path, options = {}) {
    const requestOptions = { ...options, credentials: "same-origin" };
    const headers = new Headers(options.headers || {});

    if (options.body instanceof FormData) {
      requestOptions.body = options.body;
    } else if (options.body !== undefined) {
      headers.set("Content-Type", "application/json");
      requestOptions.body = JSON.stringify(options.body);
    }
    requestOptions.headers = headers;

    const response = await fetch(`/api${path}`, requestOptions);
    if (response.status === 204) return null;

    const payload = await response.json().catch(() => ({}));
    if (!response.ok) {
      const error = new Error(payload.error || `Request failed (${response.status}).`);
      error.status = response.status;
      throw error;
    }
    return payload;
  }

  async function currentUser() {
    try {
      return await api("/auth/me");
    } catch (error) {
      if (error.status === 401) return null;
      throw error;
    }
  }

  function escapeHtml(value) {
    return String(value ?? "").replace(/[&<>"']/g, (character) => ({
      "&": "&amp;",
      "<": "&lt;",
      ">": "&gt;",
      '"': "&quot;",
      "'": "&#39;"
    })[character]);
  }

  function formatMoney(value) {
    return new Intl.NumberFormat(undefined, {
      style: "currency",
      currency: "USD"
    }).format(Number(value) || 0);
  }

  function showNotice(message, kind = "info") {
    const area = document.querySelector("#notice");
    if (!area) return;
    area.innerHTML = `<div class="notice-message ${kind}">${escapeHtml(message)}</div>`;
    area.focus?.();
  }

  function emptyState(title, message, linkText, href) {
    const link = linkText && href
      ? `<p><a class="button secondary" href="${escapeHtml(href)}">${escapeHtml(linkText)}</a></p>`
      : "";
    return `<div class="empty-state"><strong>${escapeHtml(title)}</strong><span>${escapeHtml(message)}</span>${link}</div>`;
  }

  window.Marketplace = { api, currentUser, escapeHtml, formatMoney, showNotice, emptyState };
})();