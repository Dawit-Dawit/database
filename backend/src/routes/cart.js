const express = require("express");
const pool = require("../db");
const authenticate = require("../middleware/auth");

const router = express.Router();

function validId(value) {
  return /^\d+$/.test(String(value));
}

function positiveQuantity(value) {
  const quantity = Number(value);
  return Number.isInteger(quantity) && quantity > 0 ? quantity : null;
}

router.get("/", authenticate, async (req, res, next) => {
  try {
    const result = await pool.query(
      `SELECT ci.product_id, p.name, p.price, ci.quantity,
              p.quantity AS available_quantity, p.image_url,
              (p.price * ci.quantity) AS line_total
       FROM cart_items ci
       JOIN products p ON p.id = ci.product_id
       WHERE ci.user_id = $1
       ORDER BY p.name`,
      [req.user.id]
    );

    const items = result.rows.map((item) => ({
      ...item,
      is_available: Number(item.available_quantity) >= Number(item.quantity)
    }));
    const subtotal = items.reduce(
      (total, item) => total + Number(item.line_total),
      0
    );

    return res.json({ items, subtotal: subtotal.toFixed(2) });
  } catch (error) {
    return next(error);
  }
});

router.post("/items", authenticate, async (req, res, next) => {
  const productId = req.body.product_id;
  const quantity = positiveQuantity(req.body.quantity ?? 1);
  const client = await pool.connect();

  try {
    if (!validId(productId)) {
      return res.status(400).json({ error: "A positive product_id is required." });
    }
    if (!quantity) {
      return res.status(400).json({ error: "Quantity must be a positive whole number." });
    }

    await client.query("BEGIN");
    const product = await client.query(
      `SELECT id, seller_id, quantity
       FROM products
       WHERE id = $1
       FOR UPDATE`,
      [productId]
    );

    if (product.rows.length === 0) {
      await client.query("ROLLBACK");
      return res.status(404).json({ error: "Product not found." });
    }

    const listing = product.rows[0];
    if (Number(listing.seller_id) === req.user.id) {
      await client.query("ROLLBACK");
      return res.status(409).json({ error: "You cannot add your own listing to the cart." });
    }
    if (Number(listing.quantity) < quantity) {
      await client.query("ROLLBACK");
      return res.status(409).json({ error: "The requested quantity exceeds available stock." });
    }

    const existing = await client.query(
      `SELECT quantity
       FROM cart_items
       WHERE user_id = $1 AND product_id = $2
       FOR UPDATE`,
      [req.user.id, productId]
    );
    let cartQuantity;

    if (existing.rows.length > 0) {
      cartQuantity = Number(existing.rows[0].quantity) + quantity;
      if (cartQuantity > Number(listing.quantity)) {
        await client.query("ROLLBACK");
        return res.status(409).json({ error: "The requested quantity exceeds available stock." });
      }
      await client.query(
        `UPDATE cart_items
         SET quantity = $1
         WHERE user_id = $2 AND product_id = $3`,
        [cartQuantity, req.user.id, productId]
      );
    } else {
      cartQuantity = quantity;
      await client.query(
        `INSERT INTO cart_items (user_id, product_id, quantity)
         VALUES ($1, $2, $3)`,
        [req.user.id, productId, cartQuantity]
      );
    }

    await client.query("COMMIT");
    return res.status(existing.rows.length > 0 ? 200 : 201).json({
      message: "Item added to cart.",
      quantity: cartQuantity
    });
  } catch (error) {
    await client.query("ROLLBACK").catch(() => {});
    return next(error);
  } finally {
    client.release();
  }
});

router.put("/items/:productId", authenticate, async (req, res, next) => {
  const quantity = positiveQuantity(req.body.quantity);
  const productId = req.params.productId;
  const client = await pool.connect();

  try {
    if (!validId(productId)) {
      return res.status(400).json({ error: "Invalid product ID." });
    }
    if (!quantity) {
      return res.status(400).json({ error: "Quantity must be a positive whole number." });
    }

    await client.query("BEGIN");
    const listing = await client.query(
      `SELECT id, seller_id, quantity
       FROM products
       WHERE id = $1
       FOR UPDATE`,
      [productId]
    );
    if (listing.rows.length === 0) {
      await client.query("ROLLBACK");
      return res.status(404).json({ error: "Product not found." });
    }
    if (Number(listing.rows[0].seller_id) === req.user.id) {
      await client.query("ROLLBACK");
      return res.status(409).json({ error: "You cannot purchase your own listing." });
    }
    if (Number(listing.rows[0].quantity) < quantity) {
      await client.query("ROLLBACK");
      return res.status(409).json({ error: "The requested quantity exceeds available stock." });
    }

    const result = await client.query(
      `UPDATE cart_items
       SET quantity = $1
       WHERE user_id = $2 AND product_id = $3
       RETURNING quantity`,
      [quantity, req.user.id, productId]
    );
    if (result.rows.length === 0) {
      await client.query("ROLLBACK");
      return res.status(404).json({ error: "Cart item not found." });
    }

    await client.query("COMMIT");
    return res.json({ quantity: result.rows[0].quantity });
  } catch (error) {
    await client.query("ROLLBACK").catch(() => {});
    return next(error);
  } finally {
    client.release();
  }
});

router.delete("/items/:productId", authenticate, async (req, res, next) => {
  try {
    if (!validId(req.params.productId)) {
      return res.status(400).json({ error: "Invalid product ID." });
    }
    const result = await pool.query(
      `DELETE FROM cart_items
       WHERE user_id = $1 AND product_id = $2
       RETURNING id`,
      [req.user.id, req.params.productId]
    );
    if (result.rows.length === 0) {
      return res.status(404).json({ error: "Cart item not found." });
    }
    return res.status(204).send();
  } catch (error) {
    return next(error);
  }
});

module.exports = router;
