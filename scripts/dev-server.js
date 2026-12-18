const app = require("../backend/src/app");

const port = Number(process.env.PORT) || 3000;
app.listen(port, () => {
  console.log(`Market Lane running at http://localhost:${port}`);
});
