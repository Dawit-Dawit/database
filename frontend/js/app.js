(function () {
  const { api, currentUser, escapeHtml, formatMoney, showNotice, emptyState } = window.Marketplace;
  const page = document.body.dataset.page;
  const pageShell = document.querySelector("main");
  const pendingNotice = sessionStorage.getItem("marketplace-notice");
  if (pendingNotice) {
    sessionStorage.removeItem("marketplace-notice");
    showNotice(pendingNotice, "error");
  }
  const pendingSuccess = sessionStorage.getItem("marketplace-success");
  if (pendingSuccess) {
    sessionStorage.removeItem("marketplace-success");
    showNotice(pendingSuccess, "success");
  }

  function imageMarkup(url, alt, className = "product-image") {
    if (!url) {
      return `<div class="${className} placeholder" aria-label="No image available">No image</div>`;
    }
    return `<div class="${className}"><img src="${escapeHtml(url)}" alt="${escapeHtml(alt)}" loading="lazy"></div>`;
  }

  function productCard(product) {
    const detailsUrl = `product-details.html?id=${encodeURIComponent(product.id)}`;
    return `
      <article class="product-card">
        <a href="${detailsUrl}">
          ${imageMarkup(product.image_url, product.name)}
          <div class="product-card-content">
            <h3>${escapeHtml(product.name)}</h3>
            <p class="product-price">${formatMoney(product.price)}</p>
            <div class="product-meta"><span>${escapeHtml(product.seller_name || "Marketplace seller")}</span><span>${product.quantity} in stock</span></div>
          </div>
        </a>
      </article>`;
  }

  function setLoading(container, message) {
    container.innerHTML = `<p class="loading">${escapeHtml(message)}</p>`;
  }

  function loginRedirect() {
    const next = `${location.pathname.split("/").pop()}${location.search}`;
    location.href = `login.html?next=${encodeURIComponent(next)}`;
  }

  async function requireUser() {
    try {
      const user = await currentUser();
      if (!user) loginRedirect();
      return user;
    } catch (error) {
      showNotice(error.message, "error");
      return null;
    }
  }

  function uploadImage(file, purpose) {
    const formData = new FormData();
    formData.append("image", file);
    formData.append("purpose", purpose);
    return api("/uploads/images", { method: "POST", body: formData });
  }

  async function loadProductGrid(container, search, limit, offset, append) {
    const query = new URLSearchParams({ limit: String(limit), offset: String(offset) });
    if (search) query.set("search", search);
    const data = await api(`/products?${query}`);
    const cards = data.products.map(productCard).join("");
    if (!append) container.innerHTML = "";
    if (!cards && !append) {
      container.innerHTML = emptyState("No listings found", "Try another search or check back later.", "Clear search", "products.html");
    } else {
      container.insertAdjacentHTML("beforeend", cards);
    }
    return data.products.length;
  }

  async function initHome() {
    document.querySelector("#home-search")?.addEventListener("submit", (event) => {
      event.preventDefault();
      const search = document.querySelector("#home-search-input").value.trim();
      location.href = `products.html${search ? `?search=${encodeURIComponent(search)}` : ""}`;
    });
    const grid = document.querySelector("#featured-products");
    try {
      const count = await loadProductGrid(grid, "", 6, 0, false);
      if (count === 0) {
        grid.innerHTML = emptyState("No listings yet", "Be the first to add something to the marketplace.", "Sell a product", "add-product.html");
      }
    } catch (error) {
      grid.innerHTML = emptyState("Listings unavailable", error.message, "Try again", "index.html");
    }
  }

  async function initProducts() {
    const form = document.querySelector("#product-search-form");
    const input = document.querySelector("#product-search");
    const grid = document.querySelector("#product-grid");
    const countLabel = document.querySelector("#result-count");
    const moreButton = document.querySelector("#load-more");
    const limit = 12;
    let offset = 0;
    let search = new URLSearchParams(location.search).get("search") || "";
    input.value = search;

    async function refresh(append = false) {
      if (!append) {
        offset = 0;
        setLoading(grid, "Searching listings…");
      }
      try {
        const received = await loadProductGrid(grid, search, limit, offset, append);
        countLabel.textContent = append ? "More available listings" : `${received} listing${received === 1 ? "" : "s"} shown`;
        if (received === limit) {
          moreButton.hidden = false;
          offset += received;
        } else {
          moreButton.hidden = true;
        }
      } catch (error) {
        grid.innerHTML = emptyState("Could not load products", error.message, "Try again", "products.html");
        moreButton.hidden = true;
      }
    }

    form.addEventListener("submit", (event) => {
      event.preventDefault();
      search = input.value.trim();
      const next = new URL(location.href);
      if (search) next.searchParams.set("search", search);
      else next.searchParams.delete("search");
      history.replaceState(null, "", next);
      refresh();
    });
    moreButton.addEventListener("click", () => refresh(true));
    await refresh();
  }

  async function initProductDetails() {
    const container = document.querySelector("#product-detail");
    const id = new URLSearchParams(location.search).get("id");
    if (!id || !/^\d+$/.test(id)) {
      container.innerHTML = emptyState("Product not found", "Choose a listing from the products page.", "Browse products", "products.html");
      return;
    }
    try {
      const data = await api(`/products/${encodeURIComponent(id)}`);
      const product = data.product;
      document.title = `${product.name} | Market Lane`;
      container.innerHTML = `
        <div class="detail-layout">
          ${imageMarkup(product.image_url, product.name, "detail-image")}
          <section class="detail-copy">
            <p class="eyebrow">Product details</p>
            <h1>${escapeHtml(product.name)}</h1>
            <p class="detail-price">${formatMoney(product.price)}</p>
            <p>${escapeHtml(product.description)}</p>
            <p class="detail-stock">Seller: ${escapeHtml(product.seller_name)} · ${product.quantity > 0 ? `${product.quantity} available` : "Out of stock"}</p>
            ${product.quantity > 0 ? `
              <form id="add-to-cart-form" class="quantity-row">
                <div class="field"><label for="detail-quantity">Quantity</label><input id="detail-quantity" type="number" min="1" max="${product.quantity}" value="1" required></div>
                <button type="submit">Add to cart</button>
              </form>` : ""}
            <a href="products.html">Back to products</a>
          </section>
        </div>`;

      document.querySelector("#add-to-cart-form")?.addEventListener("submit", async (event) => {
        event.preventDefault();
        const quantity = Number(document.querySelector("#detail-quantity").value);
        try {
          await api("/cart/items", { method: "POST", body: { product_id: Number(product.id), quantity } });
          showNotice("Added to your cart.", "success");
        } catch (error) {
          showNotice(error.message, "error");
        }
      });
    } catch (error) {
      container.innerHTML = emptyState("Product unavailable", error.message, "Browse products", "products.html");
    }
  }

  async function initLogin() {
    document.querySelector("#login-form").addEventListener("submit", async (event) => {
      event.preventDefault();
      const form = new FormData(event.currentTarget);
      try {
        await api("/auth/login", {
          method: "POST",
          body: { email: form.get("email"), password: form.get("password") }
        });
        const next = new URLSearchParams(location.search).get("next");
        const safeNext = next && /^[\w.-]+\.html(?:\?[\w=&%-]*)?$/.test(next);
        location.href = safeNext ? next : "index.html";
      } catch (error) {
        showNotice(error.message, "error");
      }
    });
  }

  async function initRegister() {
    document.querySelector("#register-form").addEventListener("submit", async (event) => {
      event.preventDefault();
      const form = new FormData(event.currentTarget);
      const submit = event.currentTarget.querySelector("button[type=submit]");
      submit.disabled = true;
      try {
        await api("/auth/register", {
          method: "POST",
          body: {
            full_name: form.get("full_name"),
            email: form.get("email"),
            password: form.get("password")
          }
        });
        const image = form.get("profile_image");
        if (image && image.size) {
          try {
            await uploadImage(image, "profile");
          } catch (error) {
            sessionStorage.setItem(
              "marketplace-notice",
              `Your account was created, but the picture could not be uploaded: ${error.message}`
            );
          }
        }
        location.href = "profile.html";
      } catch (error) {
        showNotice(error.message, "error");
        submit.disabled = false;
      }
    });
  }

  async function initAddProduct() {
    if (!await requireUser()) return;
    document.querySelector("#add-product-form").addEventListener("submit", async (event) => {
      event.preventDefault();
      const form = new FormData(event.currentTarget);
      const submit = event.currentTarget.querySelector("button[type=submit]");
      submit.disabled = true;
      try {
        let image = { image_url: "", image_public_id: "" };
        const file = form.get("image");
        if (file && file.size) image = await uploadImage(file, "product");
        await api("/products", {
          method: "POST",
          body: {
            name: form.get("name"),
            description: form.get("description"),
            price: Number(form.get("price")),
            quantity: Number(form.get("quantity")),
            image_url: image.image_url,
            image_public_id: image.image_public_id
          }
        });
        sessionStorage.setItem("marketplace-success", "Product published successfully.");
        location.href = "my-products.html";
      } catch (error) {
        showNotice(error.message, "error");
        submit.disabled = false;
      }
    });
  }

  function listingRow(product) {
    const thumb = product.image_url
      ? `<div class="listing-thumb"><img src="${escapeHtml(product.image_url)}" alt="" loading="lazy"></div>`
      : '<div class="listing-thumb">No image</div>';
    return `
      <article class="listing-row" data-product-id="${product.id}">
        ${thumb}
        <div><h3>${escapeHtml(product.name)}</h3><p class="muted small">${escapeHtml(product.description)}</p>
          <p class="product-price">${formatMoney(product.price)} <span class="stock-label">· ${product.quantity} in stock</span></p></div>
        <div class="listing-actions"><button class="secondary" type="button" data-edit>Edit</button><button class="danger" type="button" data-delete>Delete</button></div>
      </article>`;
  }

  async function initMyProducts() {
    if (!await requireUser()) return;
    const list = document.querySelector("#my-products-list");
    const dialog = document.querySelector("#edit-product-dialog");
    const formElement = document.querySelector("#edit-product-form");
    const productsById = new Map();

    async function load() {
      try {
        const data = await api("/products/mine");
        productsById.clear();
        data.products.forEach((product) => productsById.set(String(product.id), product));
        document.querySelector("#seller-count").textContent = `${data.products.length} listing${data.products.length === 1 ? "" : "s"}`;
        list.innerHTML = data.products.length
          ? data.products.map(listingRow).join("")
          : emptyState("No products listed", "Your listings will appear here.", "Add a product", "add-product.html");
      } catch (error) {
        list.innerHTML = emptyState("Could not load listings", error.message);
      }
    }

    list.addEventListener("click", async (event) => {
      const row = event.target.closest("[data-product-id]");
      if (!row) return;
      const product = productsById.get(row.dataset.productId);
      if (!product) return;
      if (event.target.closest("[data-edit]")) {
        formElement.elements.product_id.value = product.id;
        formElement.elements.name.value = product.name;
        formElement.elements.description.value = product.description;
        formElement.elements.price.value = product.price;
        formElement.elements.quantity.value = product.quantity;
        formElement.elements.image_url.value = product.image_url || "";
        formElement.elements.image_public_id.value = product.image_public_id || "";
        formElement.elements.image.value = "";
        document.querySelector("#remove-image").checked = false;
        dialog.showModal();
      }
      if (event.target.closest("[data-delete]") && confirm(`Delete “${product.name}”?`)) {
        try {
          await api(`/products/${product.id}`, { method: "DELETE" });
          showNotice("Product deleted.", "success");
          await load();
        } catch (error) {
          showNotice(error.message, "error");
        }
      }
    });

    dialog.querySelectorAll("[data-close-dialog]").forEach((button) => {
      button.addEventListener("click", () => dialog.close());
    });
    formElement.addEventListener("submit", async (event) => {
      event.preventDefault();
      const form = new FormData(formElement);
      const productId = form.get("product_id");
      const submit = formElement.querySelector("button[type=submit]");
      submit.disabled = true;
      try {
        let imageUrl = form.get("image_url");
        let imagePublicId = form.get("image_public_id");
        if (document.querySelector("#remove-image").checked) {
          imageUrl = "";
          imagePublicId = "";
        }
        const file = form.get("image");
        if (file && file.size) {
          const uploaded = await uploadImage(file, "product");
          imageUrl = uploaded.image_url;
          imagePublicId = uploaded.image_public_id;
        }
        await api(`/products/${productId}`, {
          method: "PUT",
          body: {
            name: form.get("name"),
            description: form.get("description"),
            price: Number(form.get("price")),
            quantity: Number(form.get("quantity")),
            image_url: imageUrl,
            image_public_id: imagePublicId
          }
        });
        dialog.close();
        showNotice("Product updated.", "success");
        await load();
      } catch (error) {
        showNotice(error.message, "error");
      } finally {
        submit.disabled = false;
      }
    });
    await load();
  }

  async function initCart() {
    if (!await requireUser()) return;
    const container = document.querySelector("#cart-content");

    async function load() {
      try {
        const cart = await api("/cart");
        if (!cart.items.length) {
          container.innerHTML = emptyState("Your cart is empty", "Browse listings and add something useful.", "Browse products", "products.html");
          return;
        }
        const rows = cart.items.map((item) => `
          <article class="cart-line" data-product-id="${item.product_id}">
            ${item.image_url ? `<div class="listing-thumb"><img src="${escapeHtml(item.image_url)}" alt="" loading="lazy"></div>` : '<div class="listing-thumb">No image</div>'}
            <div><h3>${escapeHtml(item.name)}</h3><p class="muted small">${formatMoney(item.price)} each · ${item.available_quantity} available</p><p class="product-price">${formatMoney(item.line_total)}</p>${item.is_available ? "" : '<p class="notice-message error">Stock changed. Reduce this quantity to continue.</p>'}</div>
            <div class="cart-controls"><div class="field"><label for="qty-${item.product_id}">Quantity</label><input id="qty-${item.product_id}" type="number" min="1" max="${item.available_quantity}" value="${item.quantity}" data-quantity></div><button class="secondary" type="button" data-update>Update</button><button class="ghost" type="button" data-remove>Remove</button></div>
          </article>`).join("");
        const unavailable = cart.items.some((item) => !item.is_available);
        container.innerHTML = `
          <div class="cart-layout"><div id="cart-items">${rows}</div>
            <aside class="order-summary"><h2>Summary</h2><p class="muted small">Prices are checked again at checkout.</p><div class="summary-total"><span>Subtotal</span><span>${formatMoney(cart.subtotal)}</span></div>
              ${unavailable ? '<p class="muted small">Update items to match current stock before checkout.</p>' : '<a class="button" href="checkout.html">Continue to checkout</a>'}
            </aside>
          </div>`;
      } catch (error) {
        container.innerHTML = emptyState("Could not load your cart", error.message);
      }
    }

    container.addEventListener("click", async (event) => {
      const row = event.target.closest("[data-product-id]");
      if (!row) return;
      const id = row.dataset.productId;
      try {
        if (event.target.closest("[data-update]")) {
          const quantity = Number(row.querySelector("[data-quantity]").value);
          await api(`/cart/items/${id}`, { method: "PUT", body: { quantity } });
          await load();
        }
        if (event.target.closest("[data-remove]")) {
          await api(`/cart/items/${id}`, { method: "DELETE" });
          await load();
        }
      } catch (error) {
        showNotice(error.message, "error");
      }
    });
    await load();
  }

  async function initCheckout() {
    if (!await requireUser()) return;
    const container = document.querySelector("#checkout-content");
    try {
      const cart = await api("/cart");
      if (!cart.items.length) {
        container.innerHTML = emptyState("Nothing to check out", "Your cart is empty.", "Browse products", "products.html");
        return;
      }
      const lines = cart.items.map((item) => `
        <li>${escapeHtml(item.name)} × ${item.quantity} <span>${formatMoney(item.line_total)}</span></li>`).join("");
      const unavailable = cart.items.some((item) => !item.is_available);
      container.innerHTML = `
        <div class="cart-layout"><section><h2>Items</h2><ul class="order-items">${lines}</ul><p class="muted small">Inventory is checked again when you place the order.</p></section>
          <aside class="order-summary"><h2>Order total</h2><div class="summary-total"><span>Total</span><span>${formatMoney(cart.subtotal)}</span></div>
            ${unavailable ? '<p class="notice-message error">Update your cart to match current stock.</p>' : '<button id="place-order" type="button">Place order</button>'}
          </aside>
        </div>`;
      document.querySelector("#place-order")?.addEventListener("click", async (event) => {
        event.currentTarget.disabled = true;
        try {
          const order = await api("/orders", { method: "POST" });
          container.innerHTML = `<section class="empty-state"><strong>Order placed</strong><p>Order #${escapeHtml(order.order_id)} · ${formatMoney(order.total_amount)} · ${escapeHtml(order.status)}</p><a class="button" href="orders.html">View your orders</a></section>`;
        } catch (error) {
          showNotice(error.message, "error");
          event.currentTarget.disabled = false;
        }
      });
    } catch (error) {
      container.innerHTML = emptyState("Checkout unavailable", error.message, "Return to cart", "cart.html");
    }
  }

  function orderMarkup(order) {
    const items = (order.items || []).map((item) =>
      `<li>${escapeHtml(item.name)} × ${item.quantity} · ${formatMoney(item.unit_price)}</li>`).join("");
    return `
      <article class="order-entry">
        <div class="order-entry-header"><div><h2>Order #${escapeHtml(order.id)}</h2><p class="muted small">${escapeHtml(order.created_at)}</p></div><span class="status">${escapeHtml(order.status)}</span></div>
        <ul class="order-items">${items}</ul>
        <p><strong>Total ${formatMoney(order.total_amount)}</strong></p>
        <a href="orders.html?id=${encodeURIComponent(order.id)}">Order details</a>
      </article>`;
  }

  async function initOrders() {
    if (!await requireUser()) return;
    const container = document.querySelector("#orders-list");
    try {
      const orderId = new URLSearchParams(location.search).get("id");
      if (orderId) {
        const data = await api(`/orders/${encodeURIComponent(orderId)}`);
        container.innerHTML = orderMarkup(data.order) + '<p><a href="orders.html">All orders</a></p>';
        return;
      }
      const data = await api("/orders");
      container.innerHTML = data.orders.length
        ? `<div class="order-list">${data.orders.map(orderMarkup).join("")}</div>`
        : emptyState("No orders yet", "Orders you place will appear here.", "Browse products", "products.html");
    } catch (error) {
      container.innerHTML = emptyState("Could not load orders", error.message);
    }
  }

  async function initProfile() {
    if (!await requireUser()) return;
    const nameInput = document.querySelector("#profile-name");
    const avatar = document.querySelector("#profile-avatar");
    const email = document.querySelector("#profile-email");
    try {
      const user = await currentUser();
      if (!user) return loginRedirect();
      nameInput.value = user.full_name;
      email.textContent = user.email;
      avatar.innerHTML = user.profile_image_url
        ? `<img src="${escapeHtml(user.profile_image_url)}" alt="Profile picture">`
        : escapeHtml(user.full_name.slice(0, 1).toUpperCase());
    } catch (error) {
      showNotice(error.message, "error");
      return;
    }

    document.querySelector("#profile-form").addEventListener("submit", async (event) => {
      event.preventDefault();
      const form = new FormData(event.currentTarget);
      const submit = event.currentTarget.querySelector("button[type=submit]");
      submit.disabled = true;
      try {
        await api("/auth/profile", { method: "PUT", body: { full_name: form.get("full_name") } });
        const image = form.get("profile_image");
        if (image && image.size) await uploadImage(image, "profile");
        showNotice("Profile saved.", "success");
        await initProfileView();
      } catch (error) {
        showNotice(error.message, "error");
      } finally {
        submit.disabled = false;
      }
    });
  }

  async function initProfileView() {
    const user = await currentUser();
    if (!user) return;
    document.querySelector("#profile-name").value = user.full_name;
    document.querySelector("#profile-email").textContent = user.email;
    document.querySelector("#profile-avatar").innerHTML = user.profile_image_url
      ? `<img src="${escapeHtml(user.profile_image_url)}" alt="Profile picture">`
      : escapeHtml(user.full_name.slice(0, 1).toUpperCase());
  }

  const initializers = {
    home: initHome,
    products: initProducts,
    "product-details": initProductDetails,
    login: initLogin,
    register: initRegister,
    "add-product": initAddProduct,
    "my-products": initMyProducts,
    cart: initCart,
    checkout: initCheckout,
    orders: initOrders,
    profile: initProfile
  };

  initializers[page]?.().catch((error) => {
    showNotice(error.message || "Something went wrong.", "error");
  });
})();