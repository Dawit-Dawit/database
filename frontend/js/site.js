(function () {
  const links = [
    ["Home", "index.html"],
    ["Products", "products.html"],
    ["Sell a Product", "add-product.html"],
    ["My Products", "my-products.html"],
    ["Cart", "cart.html"],
    ["My Orders", "orders.html"],
    ["Profile", "profile.html"]
  ];

  async function renderNavigation() {
    const header = document.querySelector("#site-header");
    if (!header) return;

    let user = null;
    try {
      user = await Marketplace.currentUser();
    } catch (_) {
      user = null;
    }
    window.marketplaceUser = user;

    const pageName = location.pathname.split("/").pop() || "index.html";
    const pageLinks = links.map(([label, href]) => {
      const active = pageName === href ? ' aria-current="page"' : "";
      return `<a href="${href}"${active}>${label}</a>`;
    }).join("");
    const accountLinks = user
      ? `<button type="button" data-logout>Log out</button>`
      : '<a href="login.html">Log in</a><a class="nav-strong" href="register.html">Register</a>';

    header.innerHTML = `
      <a class="brand" href="index.html"><span class="brand-mark" aria-hidden="true">M</span><span>Market Lane</span></a>
      <nav class="main-nav" aria-label="Main navigation">${pageLinks}${accountLinks}</nav>`;

    header.querySelector("[data-logout]")?.addEventListener("click", async () => {
      try {
        await Marketplace.api("/auth/logout", { method: "POST" });
        location.href = "index.html";
      } catch (error) {
        Marketplace.showNotice(error.message, "error");
      }
    });
  }

  renderNavigation();
})();