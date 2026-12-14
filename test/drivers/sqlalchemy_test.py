"""SQLAlchemy 2 over psycopg 3 against rayforce-pg: Core, the ORM, the inspector.

The engine is in autocommit, and is kept from looking up hstore when it
first connects, which it does in a savepoint; at the end one without
autocommit is tried as well."""
import datetime

from sqlalchemy import (BigInteger, Boolean, Date, DateTime, Float, String, and_, create_engine,
                        delete, func, inspect, or_, select, text, update)
from sqlalchemy.exc import DBAPIError
from sqlalchemy.orm import DeclarativeBase, Mapped, Session, aliased, mapped_column

engine = create_engine("postgresql+psycopg://", isolation_level="AUTOCOMMIT",
                       connect_args={"autocommit": True}, use_native_hstore=False)


def same(got, want):
    assert got == want, f"got {got!r}, want {want!r}"


def refused(state, fn):
    """`fn` fails with that SQLSTATE: what rayforce-pg does not do yet."""
    try:
        fn()
    except DBAPIError as e:
        same(e.orig.sqlstate, state)
    else:
        raise AssertionError("it is answered now: test its answer")


class Base(DeclarativeBase):
    pass


class Order(Base):
    __tablename__ = "orders"
    id: Mapped[int] = mapped_column(BigInteger, primary_key=True, autoincrement=False)
    sym: Mapped[str] = mapped_column(String)
    qty: Mapped[int] = mapped_column(BigInteger)
    px: Mapped[float] = mapped_column(Float)
    day: Mapped[datetime.date] = mapped_column(Date)
    ts: Mapped[datetime.datetime] = mapped_column(DateTime)
    ok: Mapped[bool] = mapped_column(Boolean)


# Core, on a table that is there.
with engine.connect() as c:
    same(c.execute(text("select 1")).scalar(), 1)
    same(c.execute(text("select sym, qty from trades where qty > :q order by id"), {"q": 150}).all(),
         [("GOOG", 200), ("MSFT", 400)])

# A table is made by its DDL: a key or NOT NULL, which create_all writes, is refused.
refused("0A000", lambda: Base.metadata.create_all(engine))
with engine.connect() as c:
    c.execute(text("create table orders (id bigint, sym text, qty bigint, px float8, "
                   "day date, ts timestamp, ok bool)"))

# The inspector: tables, not yet their columns, which it asks for with
# subqueries of a kind not translated, over a table the catalog has not.
same(sorted(inspect(engine).get_table_names()), ["Odd", "Trades", "orders"])
same(inspect(engine).has_table("orders"), True)
same(inspect(engine).has_table("nope"), False)
refused("42P01", lambda: inspect(engine).get_columns("orders"))

with Session(engine) as s:
    s.add_all([Order(id=i, sym="S%d" % (i % 3), qty=i * 10, px=i + 0.5,
                     day=datetime.date(2026, 1, i), ts=datetime.datetime(2026, 1, i, 9, 30),
                     ok=i % 2 == 0) for i in range(1, 6)])
    s.commit()

    got = s.get(Order, 3)
    same((got.sym, got.qty, got.px, got.day, got.ts, got.ok),
         ("S0", 30, 3.5, datetime.date(2026, 1, 3), datetime.datetime(2026, 1, 3, 9, 30), False))
    ids = lambda q: [o.id for o in s.scalars(q)]
    same(ids(select(Order).where(Order.qty > 20).order_by(Order.id)), [3, 4, 5])
    same(ids(select(Order).where(or_(Order.sym.in_(["S1"]), and_(Order.ok, Order.px < 3)))
             .order_by(Order.id.desc())), [4, 2, 1])
    same(s.scalars(select(Order.sym).where(Order.sym.like("S%")).distinct()
                   .order_by(Order.sym)).all(), ["S0", "S1", "S2"])
    same(ids(select(Order).where(Order.sym.contains("1")).order_by(Order.id)), [1, 4])
    same(ids(select(Order).where(Order.sym.startswith("S2")).order_by(Order.id)), [2, 5])
    same(ids(select(Order).where(Order.sym.endswith("0")).order_by(Order.id)), [3])
    same(s.execute(select(func.date_trunc("month", Order.ts), func.count())
                   .group_by(func.date_trunc("month", Order.ts))).all(),
         [(datetime.datetime(2026, 1, 1), 5)])
    same(s.execute(select(Order.sym, func.count(), func.sum(Order.qty)).group_by(Order.sym)
                   .order_by(Order.sym)).all(), [("S0", 1, 30), ("S1", 2, 50), ("S2", 2, 70)])
    same(s.scalar(select(func.count()).select_from(Order)), 5)
    same(ids(select(Order).order_by(Order.id).limit(2).offset(1)), [2, 3])
    same(ids(select(Order).where(Order.day >= datetime.date(2026, 1, 4)).order_by(Order.id)), [4, 5])
    same(ids(select(Order).where(Order.ts.between(datetime.datetime(2026, 1, 1),
                                                   datetime.datetime(2026, 1, 2, 23)))
             .order_by(Order.id)), [1, 2])
    same(s.scalar(select(func.count()).select_from(Order).where(Order.sym.is_(None))), 0)
    per_sym = select(Order.sym, func.count().label("n")).group_by(Order.sym).subquery()
    same(s.scalar(select(func.max(per_sym.c.n))), 2)

    # The unit of work: a change and a delete of what was loaded.
    s.get(Order, 2).qty = 999
    s.commit()
    same(s.scalar(select(Order.qty).where(Order.id == 2)), 999)
    s.delete(s.get(Order, 5))
    s.commit()
    same(s.scalar(select(func.count()).select_from(Order)), 4)
    same(s.execute(update(Order).where(Order.sym == "S1").values(px=0.25)).rowcount, 2)
    same(s.execute(delete(Order).where(Order.id > 3)).rowcount, 1)

    # Subqueries in expressions: EXISTS, IN, and EXISTS that names the row around it.
    same(s.scalar(select(func.count()).select_from(Order).where(
        select(Order.id).where(Order.id == 1).exists())), 3)
    same(s.scalars(select(Order.id).where(
        Order.id.in_(select(Order.id).where(Order.qty > 10))).order_by(Order.id)).all(), [2, 3])
    other = aliased(Order)
    same(s.scalars(select(Order.id).where(
        select(other.id).where(other.sym == Order.sym, other.qty > 10).exists()
    ).order_by(Order.id)).all(), [2, 3])
    same(s.scalar(select(func.count()).select_from(Order).where(
        Order.qty > select(func.avg(Order.qty)).scalar_subquery())), 1)
    # By two columns, and one asked for its value for each row.
    same(s.scalars(select(Order.id).where(
        select(other.id).where(other.sym == Order.sym, other.qty == Order.qty).exists()
    ).order_by(Order.id)).all(), [1, 2, 3])
    same(s.execute(select(
        Order.id,
        select(func.max(other.qty)).where(other.sym == Order.sym).scalar_subquery(),
        select(func.count()).select_from(other).where(
            other.sym == Order.sym, other.qty > 10).scalar_subquery(),
    ).order_by(Order.id)).all(), [(1, 10, 0), (2, 999, 1), (3, 30, 1)])

# Without autocommit SQLAlchemy opens a transaction for each connection: it
# is answered, and what a session writes is there when it commits.
plain = create_engine("postgresql+psycopg://", use_native_hstore=False)
with plain.connect() as c:
    same(c.execute(select(func.count()).select_from(Order)).scalar(), 3)
    c.execute(update(Order).where(Order.id == 1).values(qty=11))
    c.commit()
with plain.begin() as c:
    c.execute(update(Order).where(Order.id == 1).values(qty=12))
with Session(plain) as s:
    same(s.get(Order, 1).qty, 12)
    s.get(Order, 1).qty = 10
    s.commit()
    same(s.scalars(select(Order.qty).where(Order.id == 1)).one(), 10)


# What a session has written is not undone: its rollback says so.
def undone():
    with Session(plain) as s:
        s.get(Order, 1).qty = 13
        s.flush()
        s.rollback()


refused("0A000", undone)
with plain.begin() as c:
    c.execute(update(Order).where(Order.id == 1).values(qty=10))
# The lookup of hstore is in a savepoint, and there are none.
refused("0A000", lambda: create_engine("postgresql+psycopg://").connect())

Base.metadata.drop_all(engine)
same(inspect(engine).has_table("orders"), False)
