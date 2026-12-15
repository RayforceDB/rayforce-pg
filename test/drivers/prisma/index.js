// Prisma Client against rayforce-pg. The table is made by plain DDL: Prisma
// never migrates here, for a migration writes keys and runs in a transaction.
import assert from "node:assert/strict";
import { PrismaClient } from "@prisma/client";

const prisma = new PrismaClient();
const day = (i) => new Date(Date.UTC(2026, 0, i));
const order = (i) => ({
  id: BigInt(i), sym: "S" + (i % 3), qty: BigInt(i * 10), px: i + 0.5,
  day: day(i), ts: new Date(Date.UTC(2026, 0, i, 9, 30)), ok: i % 2 === 0,
});
const ids = (rows) => rows.map((r) => Number(r.id));
// What rayforce-pg does not do yet is refused, and Prisma passes the message on.
const refused = (promise) => assert.rejects(promise, (e) => String(e.message).includes("is not supported"));

assert.deepEqual(await prisma.$queryRawUnsafe("select sym, qty from trades where qty > $1 order by id", 150),
  [{ Sym: "GOOG", Qty: 200n }, { Sym: "MSFT", Qty: 400n }]);
await prisma.$executeRawUnsafe(
  "create table orders (id bigint, sym text, qty bigint, px float8, day date, ts timestamp, ok bool)");

// create() reads the row back with RETURNING; several at once go in a transaction.
for (let i = 1; i <= 5; i++) {
  const made = await prisma.order.create({ data: order(i) });
  assert.deepEqual(made, order(i));
}
assert.deepEqual(await prisma.order.createMany({ data: [order(6), order(7)] }), { count: 2 });
assert.deepEqual(await prisma.order.deleteMany({ where: { id: { gt: 5n } } }), { count: 2 });

assert.deepEqual(await prisma.order.findUnique({ where: { id: 3n } }), order(3));
assert.equal(await prisma.order.findUnique({ where: { id: 9n } }), null);
const some = (args) => prisma.order.findMany({ select: { id: true }, orderBy: { id: "asc" }, ...args });
assert.deepEqual(ids(await some({ where: { qty: { gt: 20n } } })), [3, 4, 5]);
assert.deepEqual(ids(await some({
  where: { OR: [{ sym: { in: ["S1"] } }, { ok: true, px: { lt: 3 } }] }, orderBy: { id: "desc" },
})), [4, 2, 1]);
assert.deepEqual(ids(await some({ where: { NOT: { sym: "S1" } } })), [2, 3, 5]);
assert.deepEqual(await prisma.order.findMany({
  where: { sym: { startsWith: "S" } }, distinct: ["sym"], select: { sym: true }, orderBy: { sym: "asc" },
}), [{ sym: "S0" }, { sym: "S1" }, { sym: "S2" }]);
assert.equal(await prisma.order.count({ where: { sym: { contains: "s1", mode: "insensitive" } } }), 2);
assert.equal(await prisma.order.count({ where: { sym: { endsWith: "0" } } }), 1);
assert.deepEqual(await prisma.order.groupBy({
  by: ["sym"], _count: { id: true }, _sum: { qty: true }, orderBy: { sym: "asc" },
}), [
  { _count: { id: 1 }, _sum: { qty: 30n }, sym: "S0" },
  { _count: { id: 2 }, _sum: { qty: 50n }, sym: "S1" },
  { _count: { id: 2 }, _sum: { qty: 70n }, sym: "S2" },
]);
assert.deepEqual(await prisma.order.aggregate({ _count: true, _max: { qty: true } }),
  { _count: 5, _max: { qty: 50n } });
assert.equal(await prisma.order.count(), 5);
assert.deepEqual(ids(await some({ skip: 1, take: 2 })), [2, 3]);
assert.deepEqual(ids(await some({ skip: 3 })), [4, 5]);
assert.equal(Number((await prisma.order.findFirst({ orderBy: { id: "desc" } })).id), 5);
assert.deepEqual(ids(await some({ where: { day: { gte: day(4) } } })), [4, 5]);
assert.deepEqual(ids(await some({
  where: { ts: { gte: new Date(Date.UTC(2026, 0, 1)), lt: new Date(Date.UTC(2026, 0, 2, 23)) } },
})), [1, 2]);

// update() and delete() answer with the row, by RETURNING.
const changed = await prisma.order.update({ where: { id: 2n }, data: { qty: 999n, px: 0.25 } });
assert.deepEqual(changed, { ...order(2), qty: 999n, px: 0.25 });
assert.deepEqual(await prisma.order.delete({ where: { id: 5n } }), order(5));
assert.deepEqual(await prisma.order.deleteMany({ where: { id: { gt: 3n } } }), { count: 1 });
assert.equal(await prisma.order.count(), 3);
assert.deepEqual(await prisma.$transaction([prisma.order.count()]), [3]);

// What Prisma does in a transaction of its own.
assert.deepEqual(await prisma.order.updateMany({ where: { sym: "S1" }, data: { px: 0.5 } }), { count: 1 });
assert.deepEqual(
  await prisma.$transaction([prisma.order.count(), prisma.order.count({ where: { ok: true } })]), [3, 1]);
assert.equal(await prisma.$transaction(async (tx) => tx.order.count()), 3);

await prisma.$executeRawUnsafe("drop table orders");
await prisma.$disconnect();
