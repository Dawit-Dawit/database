const pool = require("../backend/src/db");

async function checkDatabase() {
  const requiredTables = ["users", "products", "cart_items", "orders", "order_items"];

  try {
    const connection = await pool.query(
      "SELECT current_database() AS database_name, current_schema() AS current_schema"
    );

    const tables = await pool.query(
      `SELECT table_name
       FROM information_schema.tables
       WHERE table_schema = 'public'
         AND table_type = 'BASE TABLE'
       ORDER BY table_name`
    );

    const tableNames = new Set(tables.rows.map((row) => row.table_name));
    const foundTables = requiredTables.filter((name) => tableNames.has(name));
    const missingTables = requiredTables.filter((name) => !tableNames.has(name));

    console.log(`Database: ${connection.rows[0].database_name}`);
    console.log(`Schema: ${connection.rows[0].current_schema}`);
    console.log(`Required tables found: ${foundTables.length}/${requiredTables.length}`);

    if (missingTables.length > 0) {
      console.log(`Missing tables: ${missingTables.join(", ")}`);
    } else {
      for (const tableName of requiredTables) {
        const columns = await pool.query(
          `SELECT column_name, data_type, is_nullable
           FROM information_schema.columns
           WHERE table_schema = 'public' AND table_name = $1
           ORDER BY ordinal_position`,
          [tableName]
        );
        console.log(
          `${tableName}: ${columns.rows.map((column) => column.column_name).join(", ")}`
        );
      }
    }
  } finally {
    await pool.end();
  }
}

checkDatabase().catch((error) => {
  console.error(`Database check failed: ${error.message}`);
  process.exitCode = 1;
});
