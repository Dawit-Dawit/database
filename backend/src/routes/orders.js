const express = require("express");
const pool = require("../db");
const authenticate = require("../middleware/auth");

const router = express.Router();

function validId(value) {
  return /^\d+$/.test(String(value));
}

function priceToCents(price) {
  return Math.round(Number(price) * 100);
}

router.post("/", authenticate, async (req, res, next) => {
  const client = await pool.connect();

  try {
    await client.query("BEGIN");

    const cart = await client.query(
      `SELECT ci.id AS cart_item_id, ci.product_id, ci.quantity,
              p.seller_id, p.name, p.price, p.quantity AS available_quantity
       FROM cart_items ci
       JOIN products p ON p.id = ci.product_id
       WHERE ci.user_id = $1
       ORDER BY ci.product_id
       FOR UPDATE OF ci, p`,
      [req.user.id]
    );

    if (cart.rows.length === 0) {
      await client.query("ROLLBACK");
      return res.status(409).json({ error: "Your cart is empty." });
    }

    let totalCents = 0;
    for (const item of cart.rows) {
      if (Number(item.seller_id) === req.user.id) {
        await client.query("ROLLBACK");
        return res.status(409).json({ error: "You cannot purchase your own listing." });
      }
      if (Number(item.available_quantity) < Number(item.quantity)) {
        await client.query("ROLLBACK");
        return res.status(409).json({
          error: `Insufficient stock for ${item.name}.`
        });
      }
      totalCents += priceToCents(item.price) * Number(item.quantity);
    }

    const totalAmount = (totalCents / 100).toFixed(2);
    const orderResult = await client.query(
      `INSERT INTO orders (customer_id, total_amount, status)
       VALUES ($1, $2, 'pending')
       RETURNING id, customer_id, total_amount, status, created_at`,
      [req.user.id, totalAmount]
    );
    const order = orderResult.rows[0];

    for (const item of cart.rows) {
      await client.query(
        `INSERT INTO order_items
         (order_id, product_id, product_name_snapshot, quantity, unit_price)
         VALUES ($1, $2, $3, $4, $5)`,
        [
          order.id,
          item.product_id,
          item.name,
          item.quantity,
          Number(item.price).toFixed(2)
        ]
      );

      const stockResult = await client.query(
        `UPDATE products
         SET quantity = quantity - $1, updated_at = CURRENT_TIMESTAMP
         WHERE id = $2 AND quantity >= $1
         RETURNING id`,
        [item.quantity, item.product_id]
      );
      if (stockResult.rows.length === 0) {
        await client.query("ROLLBACK");
        return res.status(409).json({
          error: "Stock changed during checkout. No order was placed."
        });
      }
    }

    await client.query(
      "DELETE FROM cart_items WHERE user_id = $1",
      [req.user.id]
    );

    await client.query("COMMIT");
    return res.status(201).json({
      order_id: order.id,
      total_amount: order.total_amount,
      status: order.status
    });
  } catch (error) {
    await client.query("ROLLBACK").catch(() => {});
    return next(error);
  } finally {
    client.release();
  }
});

router.get("/", authenticate, async (req, res, next) => {
  try {
    const ordersResult = await pool.query(
      `SELECT id, customer_id, total_amount, status, created_at
       FROM orders
       WHERE customer_id = $1
       ORDER BY created_at DESC`,
      [req.user.id]
    );

    const orders = [];
    for (const order of ordersResult.rows) {
      const itemsResult = await pool.query(
        `SELECT id, product_id, product_name_snapshot AS name,
                quantity, unit_price
         FROM order_items
         WHERE order_id = $1
         ORDER BY id`,
        [order.id]
      );
      orders.push({ ...order, items: itemsResult.rows });
    }

    return res.json({ orders });
  } catch (error) {
    return next(error);
  }
});

router.get("/:id", authenticate, async (req, res, next) => {
  try {
    if (!validId(req.params.id)) {
      return res.status(400).json({ error: "Invalid order ID." });
    }

    const orderResult = await pool.query(
      `SELECT id, customer_id, total_amount, status, created_at
       FROM orders
       WHERE id = $1 AND customer_id = $2`,
      [req.params.id, req.user.id]
    );
    if (orderResult.rows.length === 0) {
      return res.status(404).json({ error: "Order not found." });
    }

    const itemsResult = await pool.query(
      `SELECT id, product_id, product_name_snapshot AS name,
              quantity, unit_price
       FROM order_items
       WHERE order_id = $1
       ORDER BY id`,
      [req.params.id]
    );

    return res.json({
      order: { ...orderResult.rows[0], items: itemsResult.rows }
    });
  } catch (error) {
    return next(error);
  }
});

module.exports = router;
