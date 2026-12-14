"""Django's ORM over psycopg 3 against rayforce-pg.

Django runs in autocommit unless told otherwise. TIME_ZONE is UTC, the zone the service names, so that Django does
not try to set another; a table is made by plain DDL and its model is
unmanaged, for migrations write keys."""
import datetime
import os

import django
from django.conf import settings

settings.configure(
    DATABASES={"default": {"ENGINE": "django.db.backends.postgresql",
                           "NAME": os.environ["PGDATABASE"], "USER": os.environ["PGUSER"],
                           "HOST": os.environ["PGHOST"], "PORT": os.environ["PGPORT"],
                           "DISABLE_SERVER_SIDE_CURSORS": True}},
    INSTALLED_APPS=[], USE_TZ=False, TIME_ZONE="UTC")
django.setup()

from django.db import DatabaseError, connection, models, transaction  # noqa: E402
from django.db.models import Count, Exists, F, Max, OuterRef, Q, Sum  # noqa: E402


class Order(models.Model):
    id = models.BigIntegerField(primary_key=True)
    sym = models.TextField()
    qty = models.BigIntegerField()
    px = models.FloatField()
    day = models.DateField()
    ts = models.DateTimeField()
    ok = models.BooleanField()

    class Meta:
        app_label = "test"
        db_table = "orders"
        managed = False


def same(got, want):
    assert got == want, f"got {got!r}, want {want!r}"


def refused(state, fn):
    """`fn` fails with that SQLSTATE: what rayforce-pg does not do yet."""
    try:
        fn()
    except DatabaseError as e:
        same(e.__cause__.sqlstate, state)
    else:
        raise AssertionError("it is answered now: test its answer")


def order(i):
    return Order(id=i, sym="S%d" % (i % 3), qty=i * 10, px=i + 0.5, day=datetime.date(2026, 1, i),
                 ts=datetime.datetime(2026, 1, i, 9, 30), ok=i % 2 == 0)


def nested():
    with transaction.atomic():
        with transaction.atomic():
            Order.objects.count()


def failing():
    with transaction.atomic():
        Order.objects.filter(id=1).update(qty=12)
        raise ValueError("after a write")


def ids(qs):
    return list(qs.values_list("id", flat=True))


with connection.cursor() as c:
    c.execute("create table orders (id bigint, sym text, qty bigint, px float8, day date, "
              "ts timestamp, ok bool)")
    c.execute("select sym, qty from trades where qty > %s order by id", [150])
    same(c.fetchall(), [("GOOG", 200), ("MSFT", 400)])

# Objects are saved one by one: several at once go as INSERT ... SELECT FROM unnest().
for i in range(1, 6):
    order(i).save(force_insert=True)
refused("0A000", lambda: Order.objects.bulk_create([order(6), order(7)]))

got = Order.objects.get(pk=3)
same((got.sym, got.qty, got.px, got.day, got.ts, got.ok),
     ("S0", 30, 3.5, datetime.date(2026, 1, 3), datetime.datetime(2026, 1, 3, 9, 30), False))
all_ = Order.objects
same(ids(all_.filter(qty__gt=20).order_by("id")), [3, 4, 5])
same(ids(all_.filter(Q(sym__in=["S1"]) | Q(ok=True, px__lt=3)).order_by("-id")), [4, 2, 1])
same(ids(all_.exclude(sym="S1").order_by("id")), [2, 3, 5])
same(list(all_.filter(sym__startswith="S").values_list("sym", flat=True).distinct()
          .order_by("sym")), ["S0", "S1", "S2"])
same(all_.filter(sym__contains="1").count(), 2)
same(all_.filter(sym__icontains="s1").count(), 2)
same(all_.filter(sym__iexact="s2").count(), 2)
same(all_.filter(sym__endswith="0").count(), 1)
same(list(all_.values("sym").annotate(n=Count("id"), q=Sum("qty")).order_by("sym")),
     [{"sym": "S0", "n": 1, "q": 30}, {"sym": "S1", "n": 2, "q": 50}, {"sym": "S2", "n": 2, "q": 70}])
same(all_.aggregate(n=Count("id"), m=Max("qty")), {"n": 5, "m": 50})
same(all_.count(), 5)
same(all_.filter(id=1).exists(), True)
same(all_.filter(id=9).exists(), False)
same(ids(all_.order_by("id")[1:3]), [2, 3])
same(all_.order_by("-id").first().id, 5)
same(ids(all_.filter(day__gte=datetime.date(2026, 1, 4)).order_by("id")), [4, 5])
same(ids(all_.filter(ts__range=(datetime.datetime(2026, 1, 1), datetime.datetime(2026, 1, 2, 23)))
         .order_by("id")), [1, 2])
same(all_.filter(day__year=2026).count(), 5)
same(all_.filter(sym__isnull=True).count(), 0)

# Changes: an object saved again, rows updated in place, an object deleted.
o = Order.objects.get(pk=2)
o.qty = 999
o.save()
same(Order.objects.get(pk=2).qty, 999)
same(all_.filter(sym="S1").update(px=0.25), 2)
same(all_.filter(id=1).update(qty=F("qty") + 1), 1)
same(Order.objects.get(pk=1).qty, 11)
Order.objects.get(pk=5).delete()
same(all_.count(), 4)

# A transaction is answered: what atomic() writes is there, and the
# delete() of a queryset, which Django does in one.
with transaction.atomic():
    same(all_.count(), 4)
    all_.filter(id=1).update(qty=12)
same(Order.objects.get(pk=1).qty, 12)
all_.filter(id=1).update(qty=11)
same(all_.filter(id__gt=3).delete()[0], 1)
same(all_.count(), 3)
# atomic() inside atomic() is a savepoint, and there are none.
refused("0A000", nested)
connection.close()
# What was written is not undone. Django is told so when it rolls back,
# closes the connection and passes on the error that made it roll back:
# the row is as the block left it.
try:
    failing()
except ValueError:
    pass
else:
    raise AssertionError("the error of the block is lost")
same(Order.objects.get(pk=1).qty, 12)
all_.filter(id=1).update(qty=11)
same(all_.filter(id__in=all_.filter(ok=True).values("id")).count(), all_.filter(ok=True).count())
same(ids(all_.filter(Exists(all_.filter(sym=OuterRef("sym"), ok=True))).order_by("id")),
     ids(all_.filter(sym__in=list(all_.filter(ok=True).values_list("sym", flat=True))).order_by("id")))
same(all_.filter(Exists(all_.filter(sym=OuterRef("sym"), qty=OuterRef("qty")))).count(),
     all_.count())
same(all_.filter(~Exists(all_.filter(sym=OuterRef("sym"), qty=OuterRef("qty"), ok=True))).count(),
     all_.filter(ok=False).count())
same("orders" in connection.introspection.table_names(), True)

with connection.cursor() as c:
    c.execute("drop table orders")
