/* Chromium's answers for small pages: boxes as "top height" pairs in document
   order, and scripts' results. Rows use explicit sizes, so no font metric is
   involved. */
static const AuthorCase layout_cases[] = {
    {"sticky footer minh",
     "<div style=\"display:flex;flex-direction:column;min-height:200px\"><h"
     "eader>head</header><main style=\"flex:1 0 auto\"><p>body</p><p>more</"
     "p></main><footer>foot</footer></div>",
     "0 200|0 20|20 160|36 20|72 20|180 20"},
    {"fixed shrinks text",
     "<div style=\"display:flex;flex-direction:column;height:100px\"><div s"
     "tyle=\"height:80px\">a</div><div style=\"height:80px\">b</div></div>",
     "0 100|0 50|50 50"},
    {"fixed beside grower",
     "<div style=\"display:flex;flex-direction:column;height:100px\"><div s"
     "tyle=\"height:80px\">a</div><div style=\"flex:1\">b b</div><div style"
     "=\"height:60px\">c</div></div>",
     "0 100|0 46|46 20|66 34"},
    {"one shrink0",
     "<div style=\"display:flex;flex-direction:column;height:100px\"><div s"
     "tyle=\"height:80px;flex-shrink:0\">a</div><div style=\"height:80px\">"
     "b</div></div>",
     "0 100|0 80|80 20"},
    {"minheight floor",
     "<div style=\"display:flex;flex-direction:column;height:60px\"><div st"
     "yle=\"height:80px;min-height:50px\">a</div><div style=\"height:80px\""
     ">b</div></div>",
     "0 60|0 50|50 20"},
    {"content min",
     "<div style=\"display:flex;flex-direction:column;height:60px\"><div st"
     "yle=\"height:80px\"><p style=\"margin:0;height:45px\">a</p></div><div"
     " style=\"height:80px\">b</div></div>",
     "0 60|0 45|0 45|45 20"},
    {"overflow hidden item",
     "<div style=\"display:flex;flex-direction:column;height:60px\"><div st"
     "yle=\"height:80px;overflow:hidden\"><p style=\"margin:0;height:45px\""
     ">a</p></div><div style=\"height:80px\">b</div></div>",
     "0 60|0 30|0 45|30 30"},
    {"grid in grower",
     "<div style=\"display:flex;flex-direction:column;height:200px\"><div s"
     "tyle=\"flex:1;display:grid;grid-template-columns:1fr 1fr\"><b>a</b><b"
     ">b</b><b>c</b><b>d</b></div></div>",
     "0 200|0 200|0 100|0 100|100 100|100 100"},
    {"grid fr in grower",
     "<div style=\"display:flex;flex-direction:column;height:200px\"><div>t"
     "</div><div style=\"flex:1;display:grid;grid-template-rows:auto 1fr au"
     "to\"><b>a</b><b>b</b><b>c</b></div></div>",
     "0 200|0 20|20 180|20 20|40 140|180 20"},
    {"shrink basis",
     "<div style=\"display:flex;flex-direction:column;height:100px\"><div s"
     "tyle=\"flex:0 1 90px\">a</div><div style=\"flex:0 2 90px\">b</div></d"
     "iv>",
     "0 100|0 63|63 37"},
    {"shrink img",
     "<div style=\"display:flex;flex-direction:column;height:60px\"><img wi"
     "dth=40 height=50><div style=\"height:40px\">b</div></div>",
     "0 60|0 50|50 20"},
    {"shrink padding",
     "<div style=\"display:flex;flex-direction:column;height:100px\"><div s"
     "tyle=\"height:80px;padding:10px\">a</div><div style=\"height:80px\">b"
     "</div></div>",
     "0 100|0 60|60 40"},
    {"grid align content",
     "<div style=\"display:flex;flex-direction:column;height:200px\"><div s"
     "tyle=\"flex:1;display:grid;align-content:center\"><b>a</b></div></div"
     ">",
     "0 200|0 200|90 20"},
    {"scroller",
     "<div style=\"display:flex;flex-direction:column;height:100px\"><div s"
     "tyle=\"height:30px\">a</div><div style=\"overflow:auto\"><p style=\"h"
     "eight:200px;margin:0\">x</p></div></div>",
     "0 100|0 20|20 80|20 200"},
    {"gap shrink",
     "<div style=\"display:flex;flex-direction:column;height:100px;gap:10px"
     "\"><div style=\"height:80px\">a</div><div style=\"height:80px\">b</di"
     "v></div>",
     "0 100|0 45|55 45"},
    {"minh grid grower",
     "<div style=\"display:flex;flex-direction:column;min-height:200px\"><d"
     "iv style=\"flex:1;display:grid;grid-template-columns:1fr 1fr\"><b>a</"
     "b><b>b</b></div><footer>f</footer></div>",
     "0 200|0 180|0 180|0 180|180 20"},
    {"header bar shrinks",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><header style=\"height:60px;display:flex;align-items:cente"
     "r\"><b></b></header><div style=\"flex:1\"><i></i><b></b></div></div><"
     "/div>",
     "0 100|0 100|0 20|0 20|20 80|20 60|80 20"},
    {"header stretch bar",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><header style=\"height:60px;display:flex\"><b></b></header"
     "><div style=\"flex:1\"><i></i><b></b></div></div></div>",
     "0 100|0 100|0 20|0 20|20 80|20 60|80 20"},
    {"basis auto height",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;\"><"
     "div style=\"flex:0 0 90px\"><b></b></div><div style=\"flex:0 0 10px\""
     "><b></b></div></div></div>",
     "0 110|0 110|0 90|0 20|90 20|90 20"},
    {"basis auto height flex1",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;\"><"
     "div style=\"flex:1 1 90px\"><b></b></div><div style=\"flex:1 1 0px\">"
     "<b></b></div></div></div>",
     "0 110|0 110|0 90|0 20|90 20|90 20"},
    {"basis minheight",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;min-"
     "height:200px\"><div style=\"flex:0 0 90px\"><b></b></div><div style="
     "\"flex:1 1 0px\"><b></b></div></div></div>",
     "0 200|0 200|0 90|0 20|90 110|90 20"},
    {"basis nogrow",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:200px\"><div style=\"flex:0 0 90px\"><b></b></div><div><b></b></di"
     "v></div></div>",
     "0 200|0 200|0 90|0 20|90 20|90 20"},
    {"nested pct",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><div style=\"height:80px\"><div style=\"height:50%\"><b></"
     "b></div></div><div style=\"height:80px\"><b></b></div></div></div>",
     "0 100|0 100|0 50|0 25|0 20|50 50|50 20"},
    {"nested col",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><div style=\"height:80px;display:flex;flex-direction:colum"
     "n;justify-content:space-between\"><b></b><b></b></div><div style=\"he"
     "ight:80px\"><b></b></div></div></div>",
     "0 100|0 100|0 50|0 20|30 20|50 50|50 20"},
    {"justify end shrink",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px;justify-content:center\"><div style=\"height:80px\"><b></b><"
     "/div><div style=\"height:80px\"><b></b></div></div></div>",
     "0 100|0 100|0 50|0 20|50 50|50 20"},
    {"reverse shrink",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column-reve"
     "rse;height:100px\"><div style=\"height:80px\"><b></b></div><div style"
     "=\"height:80px\"><b></b></div></div></div>",
     "0 100|0 100|50 50|50 20|0 50|0 20"},
    {"max-height container",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;max-"
     "height:100px\"><div style=\"height:80px\"><b></b></div><div style=\"h"
     "eight:80px\"><b></b></div></div></div>",
     "0 100|0 100|0 50|0 20|50 50|50 20"},
    {"min0 shrink",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:50px\"><div style=\"min-height:0\"><i></i></div><div style=\"min-h"
     "eight:0\"><i></i></div></div></div>",
     "0 50|0 50|0 25|0 60|25 25|25 60"},
    {"borderbox",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><div style=\"height:80px;box-sizing:border-box;padding:10p"
     "x;border:1px solid\"><b></b></div><div style=\"height:80px;margin:5px"
     "\"><b></b></div></div></div>",
     "0 100|0 100|0 51|11 20|56 39|56 20"},
    {"pct height items",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><div style=\"height:80%\"><b></b></div><div style=\"height"
     ":50%\"><b></b></div></div></div>",
     "0 100|0 100|0 62|0 20|62 38|62 20"},
    {"abs in shrunk",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><div style=\"height:80px;position:relative\"><u style=\"po"
     "sition:absolute;bottom:0;height:9px\"></u><u style=\"position:absolut"
     "e;top:0;bottom:0;left:9px\"></u></div><div style=\"height:80px\"><b><"
     "/b></div></div></div>",
     "0 100|0 100|0 50|41 9|0 50|50 50|50 20"},
    {"after item",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><div style=\"height:80px\"><b></b></div><div style=\"heigh"
     "t:80px\"><b></b></div><footer><b></b></footer></div></div>",
     "0 100|0 100|0 40|0 20|40 40|40 20|80 20|80 20"},
    {"footer margins",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;min-"
     "height:200px\"><header><b></b></header><div style=\"flex:1 0 auto\"><"
     "b style=\"margin:16px 0\"></b><b style=\"margin:16px 0\"></b></div><f"
     "ooter><b></b></footer></div></div>",
     "0 200|0 200|0 20|0 20|20 160|36 20|72 20|180 20|180 20"},
    {"margins item only",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;\"><"
     "header><b></b></header><div><b style=\"margin:16px 0\"></b></div><foo"
     "ter><b></b></footer></div></div>",
     "0 92|0 92|0 20|0 20|20 52|36 20|72 20|72 20"},
    {"margins grid item",
     "<div class=\"k\"><div style=\"display:grid\"><header><b></b></header>"
     "<div><b style=\"margin:16px 0\"></b></div><footer><b></b></footer></d"
     "iv></div>",
     "0 92|0 92|0 20|0 20|20 52|36 20|72 20|72 20"},
    {"margins growing",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:200px\"><header><b></b></header><div style=\"flex:1\"><b style=\"m"
     "argin:16px 0\"></b></div><footer><b></b></footer></div></div>",
     "0 200|0 200|0 20|0 20|20 160|36 20|180 20|180 20"},
    {"list shrink",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:100px\"><div style=\"height:30px\"><b></b></div><div style=\"heigh"
     "t:30px\"><b></b></div><div style=\"height:30px\"><b></b></div><div st"
     "yle=\"height:30px\"><b></b></div><div style=\"height:30px\"><b></b></"
     "div><div style=\"height:30px\"><b></b></div></div></div>",
     "0 100|0 100|0 20|0 20|20 20|20 20|40 20|40 20|60 20|60 20|80 20|80 20"
     "|100 20|100 20"},
    {"header grid footer",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:200px\"><header><b></b></header><div style=\"flex:1;display:grid;g"
     "rid-template-columns:1fr 1fr\"><b></b><b></b><b></b><b></b></div><foo"
     "ter><b></b></footer></div></div>",
     "0 200|0 200|0 20|0 20|20 160|20 80|20 80|100 80|100 80|180 20|180 20"},
    {"header fr footer",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:300px\"><header><b></b></header><div style=\"flex:1;display:grid;g"
     "rid-template-rows:auto 1fr auto\"><b></b><b></b><b></b></div><footer>"
     "<b></b></footer></div></div>",
     "0 300|0 300|0 20|0 20|20 260|20 20|40 220|260 20|280 20|280 20"},
    {"header center footer",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:300px\"><header><b></b></header><div style=\"flex:1;display:grid;p"
     "lace-items:center\"><b></b></div><footer><b></b></footer></div></div>",
     "0 300|0 300|0 20|0 20|20 260|140 20|280 20|280 20"},
    {"header place-content",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:300px\"><header><b></b></header><div style=\"flex:1;display:grid;p"
     "lace-content:center\"><b style=\"width:50px\"></b></div><footer><b></"
     "b></footer></div></div>",
     "0 300|0 300|0 20|0 20|20 260|140 20|280 20|280 20"},
    {"header between",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:300px\"><header><b></b></header><div style=\"flex:1;display:grid;a"
     "lign-content:space-between\"><b></b><b></b></div><footer><b></b></foo"
     "ter></div></div>",
     "0 300|0 300|0 20|0 20|20 260|20 20|260 20|280 20|280 20"},
    {"row stretch grid",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid\"><b></b><b></b></"
     "div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 60|60 60"},
    {"row stretch fr",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;grid-template-rows"
     ":auto 1fr auto\"><b></b><b></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|20 80|100 20"},
    {"grid stretch fr",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><i></i><i></i></div><div style=\"display:grid;grid-templat"
     "e-rows:auto 1fr auto;gap:5px\"><b></b><b></b><b></b></div></div></div"
     ">",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|25 70|100 20"},
    {"grid stretch auto",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><i></i><i></i></div><div style=\"display:grid;padding:7px;"
     "border:1px solid\"><b></b><b style=\"align-self:center\"></b><b style"
     "=\"align-self:end\"></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|8 35|50 20|92 20"},
    {"grid stretch nested",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><i></i><i></i></div><div style=\"display:grid\"><div style"
     "=\"display:grid\"><b></b><b></b></div></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 120|0 60|60 60"},
    {"grid stretch flexcol",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><i></i><i></i></div><div style=\"display:grid;grid-templat"
     "e-rows:auto 1fr\"><b></b><div style=\"display:flex;flex-direction:col"
     "umn;justify-content:space-between\"><b></b><b></b></div></div></div><"
     "/div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|20 100|20 20|100 20"},
    {"grid span",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;grid-template-colu"
     "mns:1fr 1fr\"><b style=\"grid-row:span 2\"></b><b></b><b></b></div></"
     "div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 120|0 60|60 60"},
    {"grid fixed rows",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;grid-template-rows"
     ":30px auto\"><b></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 30|30 90"},
    {"grid weights",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;grid-template-rows"
     ":1fr 3fr\"><b></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 30|30 90"},
    {"grid min-height fr",
     "<div class=\"k\"><div style=\"display:grid;min-height:200px;grid-temp"
     "late-rows:auto 1fr\"><b></b><b></b></div></div>",
     "0 200|0 200|0 20|20 180"},
    {"grid height100 stretched",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1\"><div style=\"display:grid;hei"
     "ght:100%\"><b></b><b></b></div></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 120|0 60|60 60"},
    {"wrap rows grid",
     "<div class=\"k\"><div style=\"display:flex;flex-wrap:wrap\"><div styl"
     "e=\"width:50%\"><i></i><i></i></div><div style=\"width:50%;display:gr"
     "id\"><b></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 60|60 60"},
    {"grid align-items start",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;align-items:start"
     "\"><b></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|60 20"},
    {"grid pct child",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid\"><b style=\"heigh"
     "t:50%\"></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 30|60 60"},
    {"grid abs child",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;position:relative"
     "\"><b></b><b></b><u style=\"position:absolute;bottom:0;right:0;width:"
     "9px;height:9px\"></u></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 60|60 60|111 9"},
    {"two grid growers",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:300px\"><div style=\"flex:1;display:grid\"><b></b><b></b></div><di"
     "v style=\"flex:2;display:grid\"><b></b><b></b></div></div></div>",
     "0 300|0 300|0 100|0 50|50 50|100 200|100 100|200 100"},
    {"grid margins",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;grid-template-rows"
     ":auto 1fr\"><b style=\"margin:4px\"></b><b style=\"margin:6px\"></b><"
     "/div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|4 20|34 80"},
    {"grid auto margin",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid\"><b></b><b style="
     "\"margin-top:auto\"></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 60|100 20"},
    {"grid implicit rows",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;grid-auto-rows:1fr"
     "\"><b></b><b></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 40|40 40|80 40"},
    {"grid max-height",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;max-height:80px\">"
     "<b></b><b></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 80|0 40|40 40"},
    {"button grid",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid;place-items:center"
     "\"><b style=\"width:20px\"></b></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|50 20"},
    {"shell auto 1fr auto",
     "<div class=\"k\"><div style=\"display:grid;height:200px;grid-template"
     "-rows:auto 1fr auto\"><b></b><b></b><b></b></div></div>",
     "0 200|0 200|0 20|20 160|180 20"},
    {"shell text",
     "<div class=\"k\"><div style=\"display:grid;height:200px;grid-template"
     "-rows:auto 1fr auto\"><header>x</header><div>y</div><footer>z</footer"
     "></div></div>",
     "0 200|0 200|0 20|20 160|180 20"},
    {"shell min-height",
     "<div class=\"k\"><div style=\"display:grid;min-height:200px;grid-temp"
     "late-rows:auto 1fr auto\"><b></b><b></b><b></b></div></div>",
     "0 200|0 200|0 20|20 160|180 20"},
    {"shell column inside",
     "<div class=\"k\"><div style=\"display:grid;height:200px;grid-template"
     "-rows:auto 1fr auto\"><b></b><div style=\"display:flex;flex-direction"
     ":column;\"><b></b><div style=\"flex:1\"><b></b></div></div><b></b></d"
     "iv></div>",
     "0 200|0 200|0 20|20 160|20 20|40 140|40 20|180 20"},
    {"shell flex col header",
     "<div class=\"k\"><div style=\"display:grid;height:200px;grid-template"
     "-rows:auto 1fr\"><header style=\"display:flex;flex-direction:column;"
     "\"><b></b><b></b></header><div style=\"display:grid;place-items:cente"
     "r\"><b></b></div></div></div>",
     "0 200|0 200|0 40|0 20|20 20|40 160|110 20"},
    {"shell overflow",
     "<div class=\"k\"><div style=\"display:grid;height:200px;grid-template"
     "-rows:auto 1fr auto\"><b></b><div><i></i><i></i><i></i><i></i></div><"
     "b></b></div></div>",
     "0 200|0 200|0 20|20 240|20 60|80 60|140 60|200 60|260 20"},
    {"shell areas",
     "<div class=\"k\"><div style=\"display:grid;height:200px;grid-template"
     "-areas:'a a' 'b c' 'd d';grid-template-rows:auto 1fr auto;grid-templa"
     "te-columns:50px 1fr\"><b style=\"grid-area:a\"></b><b style=\"grid-ar"
     "ea:b\"></b><b style=\"grid-area:c\"></b><b style=\"grid-area:d\"></b>"
     "</div></div>",
     "0 200|0 200|0 20|20 160|20 160|180 20"},
    {"shell gap",
     "<div class=\"k\"><div style=\"display:grid;height:200px;gap:10px;grid"
     "-template-rows:auto 1fr auto\"><b></b><b></b><b></b></div></div>",
     "0 200|0 200|0 20|30 140|180 20"},
    {"margins row item",
     "<div class=\"k\"><div style=\"display:flex\"><div><b style=\"margin:1"
     "6px 0;width:20px\"></b></div><div><i></i></div></div></div>",
     "0 60|0 60|0 60|16 20|0 60|0 60"},
    {"margins grid 2",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><b style=\"margin:16px 0\"></b></div><div><i></i></div></d"
     "iv></div>",
     "0 60|0 60|0 60|16 20|0 60|0 60"},
    {"margins grid nested",
     "<div class=\"k\"><div style=\"display:grid\"><div><div><b style=\"mar"
     "gin:16px 0\"></b></div></div><div><b style=\"margin:16px 0\"></b></di"
     "v></div></div>",
     "0 104|0 104|0 52|16 20|16 20|52 52|68 20"},
    {"margins col own",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;\"><"
     "div style=\"margin:5px 0\"><b style=\"margin:16px 0\"></b></div><div "
     "style=\"margin:5px 0\"><b style=\"margin:16px 0\"></b></div></div></d"
     "iv>",
     "0 124|0 124|5 52|21 20|67 52|83 20"},
    {"margins col center",
     "<div class=\"k\"><div style=\"display:flex;flex-direction:column;heig"
     "ht:200px;justify-content:center\"><div><b style=\"margin:16px 0\"></b"
     "></div></div></div>",
     "0 200|0 200|74 52|90 20"},
    {"margins grid min",
     "<div class=\"k\"><div style=\"display:grid;height:200px;align-items:c"
     "enter\"><div><b style=\"margin:16px 0\"></b></div></div></div>",
     "0 200|0 200|74 52|90 20"},
    {"row card",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;position:relative\"><b></b><u s"
     "tyle=\"position:absolute;bottom:3px;right:0;width:9px;height:9px\"></"
     "u></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|108 9"},
    {"row card nested",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;position:relative\"><b></b><div"
     "><b></b><u style=\"position:absolute;bottom:3px;right:0;width:9px;hei"
     "ght:9px\"></u></div></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|20 20|20 20|108 9"},
    {"grid card",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><i></i><i></i></div><div style=\"position:relative\"><b></"
     "b><u style=\"position:absolute;bottom:3px;right:0;width:9px;height:9p"
     "x\"></u></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|108 9"},
    {"row card inset",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;position:relative\"><b></b><u s"
     "tyle=\"position:absolute;inset:0\"></u></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|0 120"},
    {"row card column",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;position:relative;display:flex;"
     "flex-direction:column;\"><b></b><b style=\"margin-top:auto\"></b><u s"
     "tyle=\"position:absolute;bottom:3px;right:0;width:9px;height:9px\"></"
     "u></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|100 20|108 9"},
    {"row grid card column",
     "<div class=\"k\"><div style=\"display:flex\"><div style=\"flex:1\"><i"
     "></i><i></i></div><div style=\"flex:1;display:grid\"><div style=\"dis"
     "play:flex;flex-direction:column;\"><b></b><b style=\"margin-top:auto"
     "\"></b></div></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 120|0 20|100 20"},
    {"percent bottom",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><i></i><i></i></div><div style=\"position:relative\"><b></"
     "b><u style=\"position:absolute;bottom:10%;height:9px\"></u></div></di"
     "v></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|0 20|99 9"},
    {"grid card padded",
     "<div class=\"k\"><div style=\"display:grid;grid-template-columns:1fr "
     "1fr\"><div><i></i><i></i></div><div style=\"position:relative;padding"
     ":5px;border:2px solid\"><b></b><u style=\"position:absolute;bottom:3p"
     "x;right:0;width:9px;height:9px\"></u></div></div></div>",
     "0 120|0 120|0 120|0 60|60 60|0 120|7 20|106 9"},
    {"fixed pad",
     "<div style=\"display:grid;grid-template-rows:60px 1fr;height:200px\">"
     "<div style=\"padding:8px\">a</div><div style=\"padding:8px\">b</div><"
     "/div>",
     "0 200|0 60|60 140"},
    {"fixed pad bb",
     "<div style=\"display:grid;grid-template-rows:60px 1fr;height:200px\">"
     "<div style=\"padding:8px;box-sizing:border-box\">a</div><div style=\""
     "padding:8px;border:1px solid\">b</div></div>",
     "0 200|0 60|60 140"},
    {"auto pad",
     "<div style=\"display:grid;grid-template-rows:auto 1fr;height:200px\">"
     "<div style=\"padding:8px\">a</div><div style=\"padding:8px\">b</div><"
     "/div>",
     "0 200|0 36|36 164"},
    {"mc pad",
     "<div style=\"display:grid;grid-template-rows:max-content 1fr;height:2"
     "00px\"><div style=\"padding:8px\">a</div><div style=\"padding:8px\">b"
     "</div></div>",
     "0 200|0 36|36 164"},
    {"auto pad pct",
     "<div style=\"display:grid;grid-template-rows:auto 1fr;height:200px\">"
     "<div style=\"padding:2%\">a</div><div style=\"padding:8px\">b</div></"
     "div>",
     "0 200|0 32|32 168"},
    {"mc/ali/height/height",
     "<div style=\"height:300px\"><div style=\"display:grid;gap:8px;align-c"
     "ontent:start;height:100%;grid-template-rows:max-content 1fr max-conte"
     "nt 80px\"><div style=\"padding:8px\">Head</div><div style=\"height:10"
     "0%;overflow:auto\"><div style=\"height:100%\">1 2 3 4 5 6 7 8</div></"
     "div><div style=\"height:30px\"></div><div style=\"overflow:auto\"></d"
     "iv></div></div>",
     "0 300|0 300|0 36|44 130|44 130|182 30|220 80"},
    {"auto///",
     "<div style=\"height:300px\"><div style=\"display:grid;gap:8px;height:"
     "100%;grid-template-rows:auto 1fr auto 80px\"><div style=\"padding:8px"
     "\">Head</div><div style=\"overflow:auto\"><div style=\"\">1 2 3 4 5 6"
     " 7 8</div></div><div style=\"height:30px\"></div><div style=\"overflo"
     "w:auto\"></div></div></div>",
     "0 300|0 300|0 36|44 130|44 20|182 30|220 80"},
    {"ctl0",
     "<div style=\"display:flex;flex-direction:column;align-items:center;fo"
     "nt:24px/29px sans-serif;height:40px;width:300px\"><span>$</span><inpu"
     "t style=\"font:inherit;padding:0;border:0;width:100px;height:29px\"><"
     "/div>",
     "0 40|0 29|29 29"},
    {"ctl3",
     "<div style=\"display:flex;flex-direction:column;align-items:center;fo"
     "nt:24px/29px sans-serif;height:40px;width:300px\"><span>$</span><text"
     "area style=\"height:80px;width:50px\"></textarea></div>",
     "0 40|0 29|29 11"},
};

static const AuthorCase script_cases[] = {
    {"all unset rule",
     "()=>W('.a1{color:rgb(1,2,3);padding:5px;display:block;font-size:30px}"
     " .a1{all:unset}','<button class=a1>x</button>',d=>P(d.firstChild,'col"
     "or','padding-top','display','font-size','border-top-width','backgroun"
     "d-color'))",
     "rgb(0, 0, 0) ; 0px ; inline ; 16px ; 0px ; rgba(0, 0, 0, 0)"},
    {"all unset then set",
     "()=>W('.a2{all:unset;color:rgb(4,5,6);display:block}','<button class="
     "a2>x</button>',d=>P(d.firstChild,'color','padding-top','display','bor"
     "der-top-width','text-align'))",
     "rgb(4, 5, 6) ; 0px ; block ; 0px ; start"},
    {"all unset div",
     "()=>W('.a3{all:unset}','<div class=a3>x</div>',d=>P(d.firstChild,'dis"
     "play','color'))",
     "inline ; rgb(0, 0, 0)"},
    {"all initial",
     "()=>W('.a4{all:initial}','<div style=\"color:red;font-size:30px\"><b "
     "class=a4>x</b></div>',d=>P(d.querySelector('b'),'display','color','fo"
     "nt-size','font-weight'))",
     "inline ; rgb(0, 0, 0) ; 16px ; 400"},
    {"all revert",
     "()=>W('.a5{color:red;font-weight:400} .a5.a5{all:revert}','<b class=a"
     "5>x</b>',d=>P(d.firstChild,'display','font-weight'))",
     "inline ; 700"},
    {"all inherit",
     "()=>W('.a6{all:inherit}','<div style=\"padding:7px;color:rgb(1,2,3)\""
     "><b class=a6>x</b></div>',d=>P(d.querySelector('b'),'display','color'"
     ",'padding-top'))",
     "block ; rgb(1, 2, 3) ; 7px"},
    {"all unset inline",
     "()=>W('.a7{color:red;padding:4px}','<p class=a7 style=\"all:unset\">x"
     "</p>',d=>P(d.firstChild,'display','padding-top','margin-top'))",
     "inline ; 0px ; 0px"},
    {"all keeps vars",
     "()=>W('.a8{--z:5px;all:unset;padding:var(--z)}','<p class=a8>x</p>',d"
     "=>P(d.firstChild,'--z','padding-top'))",
     "5px ; 5px"},
    {"all unset geometry",
     "()=>W('.a9{all:unset;display:block;height:12px}','<h1 class=a9>x</h1>"
     "<ul class=a9><li>y</li></ul>')",
     "0 0 300 12|0 12 300 12|0 12 300 20"},
    {"grid areas template",
     "()=>W('.g1{display:grid;grid-template:\"h h\" 30px \"s m\" 50px / 80p"
     "x 1fr} .h{grid-area:h}.s{grid-area:s}.m{grid-area:m}','<div class=g1>"
     "<i class=m>m</i><i class=h>h</i><i class=s>s</i></div>')",
     "0 0 300 80|80 30 220 50|0 0 300 30|0 30 80 50"},
    {"grid shorthand rows/cols",
     "()=>W('.g2{display:grid;grid:20px 30px / 100px 1fr}','<div class=g2><"
     "i>a</i><i>b</i><i>c</i><i>d</i></div>')",
     "0 0 300 50|0 0 100 20|100 0 200 20|0 20 100 30|100 20 200 30"},
    {"grid shorthand autoflow",
     "()=>W('.g3{display:grid;grid:auto-flow 25px / 1fr 1fr 1fr}','<div cla"
     "ss=g3><i>a</i><i>b</i><i>c</i><i>d</i></div>')",
     "0 0 300 50|0 0 100 25|100 0 100 25|200 0 100 25|0 25 100 25"},
    {"grid shorthand colflow",
     "()=>W('.g4{display:grid;grid:20px 20px / auto-flow 60px}','<div class"
     "=g4><i>a</i><i>b</i><i>c</i></div>')",
     "0 0 300 40|0 0 60 20|0 20 60 20|60 0 60 20"},
    {"grid shorthand areas",
     "()=>W('.g5{display:grid;grid:\"a a\" 20px \"b c\" auto / 50px 1fr} .a"
     "{grid-area:a}.b{grid-area:b}.c{grid-area:c}','<div class=g5><i class="
     "c>c</i><i class=b>b</i><i class=a>a</i></div>')",
     "0 0 300 40|50 20 250 20|0 20 50 20|0 0 300 20"},
    {"grid shorthand none",
     "()=>W('.g6{display:grid;grid-template-columns:50px 50px;grid:none}','"
     "<div class=g6><i>a</i><i>b</i></div>')",
     "0 0 300 40|0 0 300 20|0 20 300 20"},
    {"grid template rows/cols",
     "()=>W('.g7{display:grid;grid-template:20px 1fr / repeat(3,1fr)}','<di"
     "v class=g7><i>a</i><i>b</i><i>c</i><i>d</i></div>')",
     "0 0 300 40|0 0 100 20|100 0 100 20|200 0 100 20|0 20 100 20"},
    {"grid template computed",
     "()=>W('.g8{display:grid;grid-template:[top] \"x y\" 10px [mid] \"z z"
     "\" 12px / 40px 60px}','<div class=g8></div>',d=>P(d.firstChild,'grid-"
     "template-areas','grid-template-columns'))",
     "\"x y\" \"z z\" ; 40px 60px"},
    {"grid dense",
     "()=>W('.g9{display:grid;grid:auto-flow dense / 1fr 1fr}','<div class="
     "g9><i>a</i><i style=\"grid-column:span 2\">b</i><i>c</i></div>')",
     "0 0 300 40|0 0 150 20|0 20 300 20|150 0 150 20"},
    {"scope basic",
     "()=>W('@scope (.s1){b{color:rgb(1,2,3)} :scope{color:rgb(9,9,9)}} ','"
     "<div class=s1><b>in</b></div><b>out</b>',d=>[...d.querySelectorAll('b"
     "')].map(e=>P(e,'color')).join('|')+P(d.firstChild,'color'))",
     "rgb(1, 2, 3)|rgb(0, 0, 0)rgb(9, 9, 9)"},
    {"scope limit",
     "()=>W('@scope (.s2) to (.lim){b{color:rgb(1,2,3)}}','<div class=s2><b"
     ">in</b><div class=lim><b>deep</b></div></div>',d=>[...d.querySelector"
     "All('b')].map(e=>P(e,'color')).join('|'))",
     "rgb(1, 2, 3)|rgb(0, 0, 0)"},
    {"scope amp",
     "()=>W('@scope (.s3){& > b{color:rgb(1,2,3)}}','<div class=s3><b>in</b"
     "><i><b>deep</b></i></div>',d=>[...d.querySelectorAll('b')].map(e=>P(e"
     ",'color')).join('|'))",
     "rgb(1, 2, 3)|rgb(0, 0, 0)"},
    {"scope list",
     "()=>W('@scope (.s4,.s5){b,i{color:rgb(1,2,3)}}','<div class=s4><b>1</"
     "b></div><div class=s5><i>2</i></div><b>3</b>',d=>[...d.querySelectorA"
     "ll('b,i')].map(e=>P(e,'color')).join('|'))",
     "rgb(1, 2, 3)|rgb(1, 2, 3)|rgb(0, 0, 0)"},
    {"scope spec",
     "()=>W('@scope (.s6){b{color:rgb(1,2,3)}} b{color:rgb(3,3,3)}','<div c"
     "lass=s6><b>1</b></div>',d=>P(d.querySelector('b'),'color'))",
     "rgb(1, 2, 3)"},
    {"scope media",
     "()=>W('@media screen{@scope (.s7){@media all{b{color:rgb(1,2,3)}}}}',"
     "'<div class=s7><b>1</b></div>',d=>P(d.querySelector('b'),'color'))",
     "rgb(1, 2, 3)"},
    {"bg layers final colour",
     "()=>W('.b1{background:linear-gradient(red,blue),#000080}','<div class"
     "=b1>x</div>',d=>P(d.firstChild,'background-color'))",
     "rgb(0, 0, 128)"},
    {"bg layers final rgb",
     "()=>W('.b2{background:linear-gradient(rgba(0,0,0,.2),transparent),url"
     "(x.png) no-repeat,rgb(1,2,3)}','<div class=b2>x</div>',d=>P(d.firstCh"
     "ild,'background-color'))",
     "rgb(1, 2, 3)"},
    {"bg colour in image layer",
     "()=>W('.b3{background:linear-gradient(red,blue) no-repeat rgb(4,5,6)}"
     "','<div class=b3>x</div>',d=>P(d.firstChild,'background-color'))",
     "rgb(4, 5, 6)"},
    {"bg invalid mid colour",
     "()=>W('.b4{background-color:rgb(7,7,7);background:red,linear-gradient"
     "(red,blue)}','<div class=b4>x</div>',d=>P(d.firstChild,'background-co"
     "lor'))",
     "rgb(7, 7, 7)"},
    {"bg var colour",
     "()=>W('.b5{--c:rgb(1,2,3);background:linear-gradient(red,blue),var(--"
     "c)}','<div class=b5>x</div>',d=>P(d.firstChild,'background-color'))",
     "rgb(1, 2, 3)"},
    {"all order rule",
     "()=>W('.c1{color:red;padding:4px;all:unset}','<p class=c1>x</p>',d=>P"
     "(d.firstChild,'display','padding-top','color'))",
     "inline ; 0px ; rgb(0, 0, 0)"},
    {"all order inline",
     "()=>W('','<p style=\"color:red;padding:4px;all:unset;margin:2px\">x</"
     "p>',d=>P(d.firstChild,'display','padding-top','margin-top','color'))",
     "inline ; 0px ; 2px ; rgb(0, 0, 0)"},
    {"all inline revert",
     "()=>W('p{margin:0;color:red}','<p style=\"all:revert\">x</p>',d=>P(d."
     "firstChild,'display','margin-top','color'))",
     "block ; 16px ; rgb(0, 0, 0)"},
    {"all inline inherit",
     "()=>W('','<div style=\"padding:3px\"><p style=\"all:inherit\">x</p></"
     "div>',d=>P(d.querySelector('p'),'display','padding-top','margin-top')"
     ")",
     "block ; 3px ; 0px"},
    {"all revert button",
     "()=>W('.c2{padding:0;border:0;background:red} .c2.c2{all:revert}','<b"
     "utton class=c2>x</button>',d=>P(d.firstChild,'display','background-co"
     "lor')!=='x'&&P(d.firstChild,'display'))",
     "inline-block"},
    {"grid initial",
     "()=>W('.d1{display:grid;grid-template-columns:50px 50px;grid-auto-flo"
     "w:column;grid:initial}','<div class=d1><i>a</i><i>b</i></div>')",
     "0 0 300 40|0 0 300 20|0 20 300 20"},
    {"grid names areas",
     "()=>W('.d2{display:grid;grid-template:[a] \"x\" [b] \"y\" 30px [c] / "
     "[l] 40px [r]} .q{grid-row:b;grid-column:l}','<div class=d2><i class=q"
     ">q</i></div>')",
     "0 0 300 30|0 0 40 30"},
    {"grid template keeps auto",
     "()=>W('.d3{display:grid;grid-auto-rows:33px;grid-template:none / 1fr "
     "1fr}','<div class=d3><i>q</i><i>q</i><i>q</i></div>')",
     "0 0 300 66|0 0 150 33|150 0 150 33|0 33 150 33"},
    {"grid none auto",
     "()=>W('.d4{display:grid;grid-auto-rows:33px;grid:none / 1fr 1fr}','<d"
     "iv class=d4><i>q</i><i>q</i><i>q</i></div>')",
     "0 0 300 40|0 0 150 20|150 0 150 20|0 20 150 20"},
    {"grid bad",
     "()=>W('.d5{display:grid;grid:40px / 60px;grid:auto-flow}','<div class"
     "=d5><i>q</i></div>')",
     "0 0 300 40|0 0 60 40"},
    {"grid colflow dense size",
     "()=>W('.d6{display:grid;grid:30px / auto-flow dense 40px 60px}','<div"
     " class=d6><i>q</i><i>q</i><i>q</i></div>')",
     "0 0 300 30|0 0 40 30|40 0 60 30|100 0 40 30"},
    {"grid areas nospace",
     "()=>W('.d7{display:grid;grid-template:\"a b\"\"c c\"25px/1fr 1fr} .d7"
     " i{grid-area:c}','<div class=d7><i>q</i></div>')",
     "0 0 300 25|0 0 300 25"},
    {"grid var",
     "()=>W('.d8{--r:\"a a\" 20px \"b c\" auto;display:grid;grid-template:v"
     "ar(--r) / 50px 1fr} .d8 i{grid-area:c}','<div class=d8><i>q</i></div>"
     "')",
     "0 0 300 40|50 20 250 20"},
    {"bg current",
     "()=>W('.e1{color:rgb(9,8,7);background:linear-gradient(red,blue),curr"
     "entcolor}','<div class=e1>x</div>',d=>P(d.firstChild,'background-colo"
     "r'))",
     "rgb(9, 8, 7)"},
    {"bg invalid keeps",
     "()=>W('.e2{background:rgb(1,2,3)} .e2.e2{background:#fff,url(a.png)}'"
     ",'<div class=e2>x</div>',d=>P(d.firstChild,'background-color','backgr"
     "ound-image'))",
     "rgb(1, 2, 3) ; none"},
    {"scope donut",
     "()=>W('@scope (.k1) to (.kc){b{color:rgb(1,2,3)}}','<div class=k1><b>"
     "1</b><div class=kc><b>2</b><div class=k1><b>3</b><div class=kc><b>4</"
     "b></div></div></div></div>',d=>[...d.querySelectorAll('b')].map(e=>P("
     "e,'color')).join('|'))",
     "rgb(1, 2, 3)|rgb(0, 0, 0)|rgb(1, 2, 3)|rgb(0, 0, 0)"},
    {"scope limit self",
     "()=>W('@scope (.k2) to (:scope > .kc){.kc,b{color:rgb(1,2,3)}}','<div"
     " class=k2><i><b class=kc>1</b></i><b class=kc>2</b></div>',d=>[...d.q"
     "uerySelectorAll('b')].map(e=>P(e,'color')).join('|'))",
     "rgb(1, 2, 3)|rgb(0, 0, 0)"},
    {"scope root rule",
     "()=>W('@scope (.k3) to (.kc){:scope{color:rgb(1,2,3)} > b{color:rgb(4"
     ",5,6)}}','<div class=k3>x<b>1</b><i><b>2</b></i></div>',d=>[d.firstCh"
     "ild,...d.querySelectorAll('b')].map(e=>P(e,'color')).join('|'))",
     "rgb(1, 2, 3)|rgb(4, 5, 6)|rgb(1, 2, 3)"},
    {"scope root spec",
     "()=>W('@scope (.k4){:scope{color:rgb(1,2,3)}} div{color:rgb(9,9,9)} @"
     "scope(.k5){&{color:rgb(1,2,3)}} ','<div class=k4>x</div><div class=k5"
     ">x</div>',d=>[...d.children].map(e=>P(e,'color')).join('|'))",
     "rgb(1, 2, 3)|rgb(9, 9, 9)"},
    {"scope nested",
     "()=>W('@scope (.k6){@scope (.k7){b{color:rgb(1,2,3)}} .p{b{color:rgb("
     "4,5,6)} &.q{color:rgb(7,8,9)}}}','<div class=k7><b>0</b></div><div cl"
     "ass=k6><div class=k7><b>1</b></div><div class=p><b>2</b></div><p clas"
     "s=\"p q\">3</p></div>',d=>[...d.querySelectorAll('b,p')].map(e=>P(e,'"
     "color')).join('|'))",
     "rgb(0, 0, 0)|rgb(1, 2, 3)|rgb(4, 5, 6)|rgb(7, 8, 9)"},
    {"scope toggles",
     "()=>W('@scope (.k8) to (.kc){b{color:rgb(1,2,3)}}','<div><i><b>1</b><"
     "/i></div>',d=>{const o=[],r=d.firstChild,i=r.firstChild,b=d.querySele"
     "ctor('b'),n=()=>o.push(P(b,'color'));n();r.className='k8';n();i.class"
     "Name='kc';n();i.className='k8 kc';n();i.className='kc';n();i.classNam"
     "e='';n();r.className='';n();return o.join('|')})",
     "rgb(0, 0, 0)|rgb(1, 2, 3)|rgb(0, 0, 0)|rgb(1, 2, 3)|rgb(0, 0, 0)|rgb("
     "1, 2, 3)|rgb(0, 0, 0)"},
    {"scope pseudo",
     "()=>W('@scope (.k9) to (.kc){b::before{content:\"x\";color:rgb(1,2,3)"
     "}}','<div class=k9><b>1</b></div>',d=>getComputedStyle(d.querySelecto"
     "r('b'),'::before').color)",
     "rgb(1, 2, 3)"},
    {"joined signs margin",
     "()=>['0-4px','3px 0 4px-5px','calc(2px + 3px)-8px','1px-4px 2px','1e"
     "1px -4px','5%-3px'].map(v=>P(H('<p style=\"margin:'+v+'\">'),'margin"
     "-top','margin-right')).join('|')",
     "0px ; -4px|16px ; 0px|5px ; -8px|16px ; 0px|10px ; -4px|24px ; -3px"},
    {"joined signs var",
     "()=>P(H('<p style=\"--m:0-6px;--d:2024-01-02;margin:var(--m)\">'),'m"
     "argin-right','--d')",
     "-6px ; 2024-01-02"},
    {"joined signs shadow",
     "()=>W('.js{box-shadow:inset 0-3px 0 red;text-shadow:0-2px red}','<p "
     "class=js>',d=>P(d.firstChild,'box-shadow','text-shadow'))",
     "rgb(255, 0, 0) 0px -3px 0px 0px inset ; rgb(255, 0, 0) 0px -2px 0px"},
    {"joined signs names",
     "()=>P(H('<p style=\"animation-name:fade-1-2-3;transform-origin:0-3px"
     "\">'),'animation-name','transform-origin')",
     "fade-1-2-3 ; 0px -3px"},
    {"joined signs inset",
     "()=>rect(H('<p style=\"position:relative;margin:0;inset:0 0 0-7px;tr"
     "anslate:0-3px;width:9px;height:20px\">'))",
     "-7 -3 9 20"},
    {"flex basis forms",
     "()=>['1px','50%','20px 2 0','auto 0 1','calc(1px + 2px) 3','-1px','1"
     "px 2 3 4','1px foo'].map(v=>P(H('<p style=\"flex:'+v+'\">'),'flex-gr"
     "ow','flex-shrink','flex-basis')).join('|')",
     "1 ; 1 ; 1px|1 ; 1 ; 50%|2 ; 0 ; 20px|0 ; 1 ; auto|3 ; 1 ; 3px|0 ; 1 "
     "; auto|0 ; 1 ; auto|0 ; 1 ; auto"},
    {"currentcolor colour",
     "()=>W('.cp{color:rgb(1,2,3)}.cp a{color:currentcolor}','<p class=cp>"
     "<a href=x>l</a></p>',d=>P(d.querySelector('a'),'color'))",
     "rgb(1, 2, 3)"},
    {"clipped scroll height",
     "()=>{const d=H('<div style=\"height:40px\"><div style=\"height:20px;"
     "overflow:hidden\"><div style=\"height:90px\"></div></div></div>'),e="
     "H('<div style=\"height:40px;position:relative\"><div style=\"height:"
     "20px;overflow:hidden\"><div style=\"position:absolute;top:0;width:9p"
     "x;height:70px\"></div></div></div>');return e.scrollHeight+'|'+(S.ap"
     "pend(d),d.scrollHeight)}",
     "70|40"},
    {"grid calc tracks",
     "()=>['calc(50% - 10px) 1fr','min(80px,50%) 1fr','clamp(20px,50%,90px) a"
     "uto','minmax(calc(10px + 20%),1fr) 1fr','minmax(min(100%,120px),1fr) 1f"
     "r','repeat(auto-fill,minmax(min(100%,90px),1fr))','fit-content(60px) 1f"
     "r','fit-content(calc(10% + 5px)) 1fr'].map(v=>rect(H('<div style=\"disp"
     "lay:grid;width:300px;grid-template-columns:'+v+'\"><b style=\"height:9p"
     "x\"><i style=\"display:inline-block;width:40px\"></i><i style=\"display"
     ":inline-block;width:40px\"></i></b><b></b></div>').firstChild).split(' "
     "')[2]).join('|')",
     "140|80|90|150|150|100|60|40"},
    {"grid many names",
     "()=>{const n=[...Array(40)].map((x,i)=>'n'+i);const d=H('<div style=\"d"
     "isplay:grid;width:300px;grid-template-areas:'+n.map(x=>'\\''+x+'\\'').j"
     "oin(' ')+'\"></div>');d.innerHTML=n.map(x=>'<b style=\"height:3px;grid-"
     "area:'+x+'\"></b>').join('');return [d.firstChild,d.children[20],d.chil"
     "dren[39]].map(rect).join('|')}",
     "0 0 300 3|0 60 300 3|0 117 300 3"},
    {"grid many track lists",
     "()=>{const d=H('<div>'+[...Array(40)].map((x,i)=>'<div style=\"display:"
     "grid;width:300px;grid-template-columns:'+(i+9)+'px 1fr\"><b style=\"hei"
     "ght:3px\"></b></div>').join('')+'</div>');return [0,20,39].map(i=>rect("
     "d.children[i].firstChild)).join('|')}",
     "0 0 9 3|0 60 29 3|0 117 48 3"},
    {"var unset inherits",
     "()=>W('.vi{color:rgb(1,2,3);font-weight:700;text-align:right;letter-spa"
     "cing:3px;visibility:hidden;white-space:pre;line-height:30px;width:90px}"
     ".vi p{color:red;color:var(--q);font-weight:var(--q);text-align:var(--q)"
     ";letter-spacing:var(--q);visibility:var(--q);white-space:var(--q);line-"
     "height:var(--q);width:var(--q)}','<div class=vi><p>x</p></div>',d=>P(d."
     "querySelector('p'),'color','font-weight','text-align','letter-spacing',"
     "'visibility','white-space','line-height','width'))",
     "rgb(1, 2, 3) ; 700 ; right ; 3px ; hidden ; pre ; 30px ; 90px"},
    {"invalid keeps earlier",
     "()=>[['white-space','nowrap'],['visibility','hidden'],['text-transform'"
     ",'uppercase'],['box-sizing','border-box'],['position','relative'],['dis"
     "play','flex'],['pointer-events','none'],['object-fit','cover'],['flex-d"
     "irection','column'],['flex-wrap','wrap'],['table-layout','fixed'],['ver"
     "tical-align','top'],['text-align','right'],['overflow-x','hidden'],['fl"
     "oat','left']].map(([p,v])=>P(H('<p style=\"'+p+':'+v+';'+p+':nonsense\""
     ">'),p)).join('|')",
     "nowrap|hidden|uppercase|border-box|relative|flex|none|cover|column|wrap"
     "|fixed|top|right|hidden|left"},
    {"table text-align",
     "()=>W('.ta{text-align:right}','<div class=ta><table><tr><td>x</td></tr>"
     "</table></div><center><table><tr><td>x</td></tr></table></center>',d=>["
     "...d.querySelectorAll('td')].map(e=>P(e,'text-align')).join('|'))",
     "right|start"},
    {"background calc",
     "()=>['calc(100% - 10px) 50%','calc(25% + 3px) calc(2px + 2px)','top rig"
     "ht','7px','50% -9px','30px center'].map(v=>P(H('<p style=\"background-p"
     "osition:'+v+'\">'),'background-position')).concat(['calc(100% - 20px) 7"
     "px','min(40px,50px) 9px','cover'].map(v=>P(H('<p style=\"background-siz"
     "e:'+v+'\">'),'background-size'))).join('|')",
     "calc(100% - 10px) 50%|calc(25% + 3px) 4px|100% 0%|7px 50%|50% -9px|30px"
     " 50%|calc(100% - 20px) 7px|40px 9px|cover"},
    {"background boxes",
     "()=>['url(x.png) no-repeat 3px 4px/20px 30px content-box','url(x.png) 0"
     " 0/calc(50% - 4px) 30px padding-box border-box','url(x.png)'].map(v=>P("
     "H('<p style=\"background:'+v+'\">'),'background-origin','background-cli"
     "p','background-size')).join('|')",
     "content-box ; content-box ; 20px 30px|padding-box ; border-box ; calc(5"
     "0% - 4px) 30px|padding-box ; border-box ; auto"},
    {"line widths round down",
     "()=>['1.6px','.4px','2.99px','0.01px','thin','medium'].map(v=>P(H('<p s"
     "tyle=\"border:'+v+' solid;outline:'+v+' solid\">'),'border-top-width','"
     "outline-width')).join('|')",
     "1px ; 1px|1px ; 1px|2px ; 2px|1px ; 1px|1px ; 1px|3px ; 3px"},
    {"logical radii",
     "()=>P(H('<p style=\"border-start-start-radius:3px;border-end-end-radius"
     ":calc(2px + 3px);border-start-end-radius:7px 7px;border-end-start-radiu"
     "s:9px\">'),'border-top-left-radius','border-bottom-right-radius','borde"
     "r-top-right-radius','border-bottom-left-radius')",
     "3px ; 5px ; 7px ; 9px"},
    {"translate and rotate",
     "()=>rect(H('<p style=\"margin:0;width:20px;height:40px;translate:10px 2"
     "0px;rotate:90deg\">'))",
     "0 30 40 20"},
    {"rule colour",
     "()=>P(H('<hr>'),'color')",
     "rgb(128, 128, 128)"},
    {"control states",
     "()=>W('input{margin-left:0}input:placeholder-shown{margin-left:1px}inpu"
     "t:invalid{margin-right:2px}input:read-only{margin-top:3px}input:out-of-"
     "range{margin-bottom:4px}','<input placeholder=a><input placeholder=\" "
     "\"><input placeholder=a value=b><input required><input readonly placeho"
     "lder=a><input type=number min=2 max=5 value=9><input type=email value=q"
     ">',d=>[...d.querySelectorAll('input')].map(e=>P(e,'margin-left','margin"
     "-right','margin-top','margin-bottom')).join('|'))",
     "1px ; 0px ; 0px ; 0px|1px ; 0px ; 0px ; 0px|0px ; 0px ; 0px ; 0px|0px ;"
     " 2px ; 0px ; 0px|1px ; 0px ; 3px ; 0px|0px ; 2px ; 0px ; 4px|0px ; 2px "
     "; 0px ; 0px"},
    {"state selectors",
     "()=>{const d=H('<form><input id=a placeholder=x><input id=b required><i"
     "nput id=c readonly><input id=d type=number min=2 value=1><input id=e ty"
     "pe=checkbox checked><input id=f type=radio name=r><input id=g type=radi"
     "o name=s checked><textarea id=h placeholder=y></textarea><progress id=i"
     "></progress><button id=j>k</button><p id=k lang=en-GB dir=rtl>t</p></fo"
     "rm>');return [':placeholder-shown',':valid',':invalid',':read-only',':r"
     "ead-write',':in-range',':out-of-range',':default',':indeterminate',':la"
     "ng(en)',':dir(rtl)'].map(s=>s+' '+[...d.querySelectorAll(s)].map(e=>e.i"
     "d).join('')).join('|')}",
     ":placeholder-shown ah|:valid aefghj|:invalid bd|:read-only cefgijk|:rea"
     "d-write abdh|:in-range |:out-of-range d|:default egj|:indeterminate fi|"
     ":lang(en) k|:dir(rtl) k"},
    {"value changes restyle",
     "()=>W('i{color:red}input:placeholder-shown+i{color:blue}u{color:red}u:h"
     "as(+p input:invalid){color:blue}','<input placeholder=a><i>x</i><u>y</u"
     "><p><input required></p>',d=>{const a=d.querySelector('input'),b=d.quer"
     "ySelector('p input'),f=()=>P(d.querySelector('i'),'color')+P(d.querySel"
     "ector('u'),'color'),r=[f()];a.value=b.value='z';r.push(f());a.value=b.v"
     "alue='';r.push(f());return r.join('|')})",
     "rgb(0, 0, 255)rgb(0, 0, 255)|rgb(255, 0, 0)rgb(255, 0, 0)|rgb(0, 0, 255"
     ")rgb(0, 0, 255)"},
    {"inline var values",
     "()=>{const e=H('<p>');return [['width','calc(30px * var(--m, 1))'],['co"
     "lor','rgb(var(--r))'],['margin','0 var(--r)'],['transform','translateX("
     "var(--r))'],['flex','var(--g) 1 0px'],['width','calc(1px + var(m))']].m"
     "ap(([p,v])=>{e.style.cssText='';e.style[p]=v;return e.style[p]}).join('"
     "|')}",
     "calc(30px * var(--m, 1))|rgb(var(--r))|0 var(--r)|translateX(var(--r))|"
     "var(--g) 1 0px|"},
    {"computed background layers",
     "()=>W('.q{background-position:right 10px bottom 5px;background-size:50%"
     " auto;background-repeat:no-repeat}.r{background:linear-gradient(red,red"
     ") 1px 2px/3px 4px repeat-x,linear-gradient(red,red)}.s{background-posit"
     "ion:center;text-shadow:1px 1px red}','<p class=q><p class=r><p class=s>"
     "',d=>[...d.children].map(e=>P(e,'background-position','background-size'"
     ",'background-repeat','background-position-x')).join('|'))",
     "calc(100% - 10px) calc(100% - 5px) ; 50% ; no-repeat ; calc(100% - 10px"
     ")|1px 2px, 0% 0% ; 3px 4px, auto ; repeat-x, repeat ; 1px, 0%|50% 50% ;"
     " auto ; repeat ; 50%"},
    {"computed words and clear",
     "()=>W('.q{word-break:break-all;overflow-wrap:anywhere;clear:both}','<p "
     "class=q><p>',d=>[...d.children].map(e=>P(e,'word-break','overflow-wrap'"
     ",'word-wrap','clear')).join('|'))",
     "break-all ; anywhere ; anywhere ; both|normal ; normal ; normal ; none"},
    {"computed grid placement",
     "()=>W('#g{display:grid;grid-template-areas:\"a b\"}#g .q{grid-area:b}#g"
     " .r{grid-area:1/2/3/4}#g .s{grid-column:span 2;grid-row:-1}','<div id=g"
     "><p class=q><p class=r><p class=s></div>',d=>[...d.querySelectorAll('p'"
     ")].map(e=>P(e,'grid-area','grid-row-start','grid-column','grid-column-e"
     "nd')).join('|'))",
     "b ; b ; b ; b|1 / 2 / 3 / 4 ; 1 ; 2 / 4 ; 4|-1 / span 2 ; -1 ; span 2 ;"
     " auto"},
    {"computed text decoration",
     "()=>W('.q{text-decoration:underline 2px dotted red;text-underline-offse"
     "t:3px}','<p class=q><i>x</i></p>',d=>[d.firstChild,d.querySelector('i')"
     "].map(e=>P(e,'text-decoration','text-decoration-style','text-decoration"
     "-thickness','text-underline-offset')).join('|'))",
     "underline 2px dotted rgb(255, 0, 0) ; dotted ; 2px ; 3px|none ; solid ;"
     " auto ; 3px"},
    {"computed alpha",
     "()=>[.5,.05,.7,.502].map(a=>P(H('<p style=\"color:rgba(1,2,3,'+a+')\">'"
     "),'color')).join('|')",
     "rgba(1, 2, 3, 0.5)|rgba(1, 2, 3, 0.05)|rgba(1, 2, 3, 0.7)|rgba(1, 2, 3,"
     " 0.5)"},
    {"revert to browser styles",
     "()=>W('.q{display:flex;margin:9px;padding:9px;font-size:9px;font-weight"
     ":400;color:red;text-decoration:none;list-style:none}.q.q{display:revert"
     ";margin:revert;padding:revert;font-size:revert;font-weight:revert;color"
     ":revert;text-decoration:revert;list-style:revert}','<div class=q></div>"
     "<p class=q></p><h1 class=q></h1><ul class=q><li class=q></ul><a class=q"
     " href=#></a><b class=q></b>',d=>[...d.querySelectorAll('.q')].map(e=>P("
     "e,'display','margin-top','padding-left','font-size','font-weight','text"
     "-decoration-line','list-style-type')).join('|'))",
     "block ; 0px ; 0px ; 16px ; 400 ; none ; disc|block ; 16px ; 0px ; 16px "
     "; 400 ; none ; disc|block ; 21px ; 0px ; 32px ; 700 ; none ; disc|block"
     " ; 16px ; 40px ; 16px ; 400 ; none ; disc|list-item ; 0px ; 0px ; 16px "
     "; 400 ; none ; disc|inline ; 0px ; 0px ; 16px ; 400 ; underline ; disc|"
     "inline ; 0px ; 0px ; 16px ; 700 ; none ; disc"},
    {"revert among others",
     "()=>W('section{color:blue;font-weight:700}a.q{color:inherit;font-weight"
     ":inherit;text-decoration:revert}a.r{color:revert;font-weight:400;color:"
     "red}a.s{color:revert;color:inherit}p.t{--m:3px;margin:var(--m);margin-b"
     "ottom:revert}','<section><a class=q href=#></a><a class=r href=#></a><a"
     " class=s href=#></a><p class=t><h2 style=\"font-size:9px;font-size:reve"
     "rt\"></h2></section>',d=>[...d.firstChild.children].map(e=>P(e,'color',"
     "'font-weight','text-decoration-line','margin-top','margin-bottom','font"
     "-size')).join('|'))",
     "rgb(0, 0, 255) ; 700 ; underline ; 0px ; 0px ; 16px|rgb(255, 0, 0) ; 40"
     "0 ; underline ; 0px ; 0px ; 16px|rgb(0, 0, 255) ; 700 ; underline ; 0px"
     " ; 0px ; 16px|rgb(0, 0, 255) ; 700 ; none ; 3px ; 16px ; 16px|rgb(0, 0,"
     " 255) ; 700 ; none ; 20px ; 20px ; 24px"},
    {"inherit then a value",
     "()=>W('p{color:blue;background:blue}i{color:inherit;background-color:in"
     "herit;opacity:inherit;position:relative;z-index:inherit;color:red;backg"
     "round-color:lime;opacity:.5;z-index:3}','<p><i>x</i></p>',d=>P(d.queryS"
     "elector('i'),'color','background-color','opacity','z-index'))",
     "rgb(255, 0, 0) ; rgb(0, 255, 0) ; 0.5 ; 3"},
    {"root inherits initial values",
     "()=>W('html{font:inherit;color:inherit}','<p>x</p>',d=>P(document.docum"
     "entElement,'font-size','font-weight','color')+'|'+P(d,'color'))",
     "16px ; 400 ; rgb(0, 0, 0)|rgb(0, 0, 0)"},
    {"open elements",
     "()=>{const d=H('<div><details open></details><details></details><dialog"
     " open></dialog><div open></div><div popover></div><select></select></di"
     "v>');d.querySelector('[popover]').showPopover();return [...d.children]."
     "map(e=>+e.matches(':open')).join('')+d.children[4].matches(':popover-op"
     "en')}",
     "101000true"},
    {"colors of the element",
     "()=>W('.a{background:color-mix(in srgb,currentcolor 50%,white);color:b"
     "lue}.a.b{color:red}.c{color:color-mix(in srgb,currentcolor 50%,white)}"
     ".d{color-scheme:dark}.d.l{color-scheme:light}.e{color:light-dark(#0101"
     "01,#fefefe)}.f::after{content:\"\";color:#0f0;background-color:color-m"
     "ix(in srgb,currentcolor 50%,black)}','<p class=a></p><p class=c></p><p"
     " class=\"d e\"></p><div class=d><p class=e></p><p class=\"d l e\"></p>"
     "</div><p class=f></p>',d=>{const q=d.children,a=q[0],b=q[3].children,r"
     "=[P(a,'background-color')];a.className='a b';r.push(P(a,'background-co"
     "lor'),P(q[1],'color'),P(q[2],'color'),P(b[0],'color','color-scheme'),P"
     "(b[1],'color'),getComputedStyle(q[4],'::after').backgroundColor);q[3]."
     "className='';r.push(P(b[0],'color'));return r.join('|')})",
     "rgb(128, 128, 255)|rgb(255, 128, 128)|rgb(128, 128, 128)|rgb(254, 254,"
     " 254)|rgb(254, 254, 254) ; dark|rgb(1, 1, 1)|rgb(0, 128, 0)|rgb(1, 1, "
     "1)"},
    {"custom property keywords",
     "()=>W('div{--x:#010203;--y:3px}p{--x:unset;color:VAR(--x)}i{--y:initia"
     "l;width:var(--y,5px);display:block}b{--x:{a:1;b:2};--y:4px;width:9px;d"
     "isplay:block}b{width:var(--x)}u{--z:var(--z);--w:x;color:red;color:var"
     "(--w)}','<p></p><i></i><b></b><u></u>',d=>{const e=d.children;return ["
     "P(e[0],'color'),P(e[1],'width'),P(e[2],'--x','--y'),e[2].offsetWidth>9"
     "9,P(e[3],'color')].join('|')})",
     "rgb(1, 2, 3)|5px|{a:1;b:2} ; 4px|true|rgb(0, 0, 0)"},
    {"custom property sizes",
     "()=>{const r=(n,f,j)=>[...Array(n)].map((_,i)=>f(i)).join(j||','),c=(e"
     ",p)=>getComputedStyle(e).getPropertyValue(p),l=r(60,i=>i+'% '+i+'%');r"
     "eturn [W('p{--a:'+'x'.repeat(30000)+'}','<p>',d=>c(d.firstChild,'--a')"
     ".length),W('p{--a:'+l+';clip-path:polygon(var(--a))}','<p>',d=>c(d.fir"
     "stChild,'clip-path').length>300),W('p{'+r(40,i=>'--v'+i+':var(--v'+(i+"
     "1)+')',';')+';--v40:7px;width:var(--v0)}','<p>',d=>P(d.firstChild,'wid"
     "th')),W('p{width:'+r(20,i=>'var(--q'+i,',')+',7px'+')'.repeat(20)+'}',"
     "'<p>',d=>P(d.firstChild,'width'))].join('|')}",
     "30000|true|7px|7px"},
    {"math lengths",
     "()=>{const V=(p,...l)=>W('p{font-size:20px;line-height:30px}','<p>',d="
     ">l.map(v=>{const e=d.firstChild;e.style.cssText='';e.style.setProperty"
     "(p,v);return P(e,p)}).join('|')),r=(s,n)=>s.repeat(n);return V('width'"
     ",'calc(1px + 2px*3)','calc((100% - 20px)/2)','max(1em,1rem)','round(up"
     ",33px,10px)','round(100%,30px)','mod(-7px,5px)','rem(-7px,5px)','abs(-"
     "3px)','calc(sign(-1em)*-9px)','hypot(3px,4px)','calc(pow(2,3)*1px)','c"
     "alc(sin(90deg)*8px)','calc(atan2(1,1)/1deg*1px)','calc(40px/2px*1px)',"
     "'clamp(none,50px,40px)','calc(1px+2px)','calc(1px + 2)','calc(2px*2px)"
     "','calc(-5px)','-webkit-calc(4px + 5px)','calc(100%'+r(' - 1px',60)+')"
     "','calc('+r('(',30)+'6px'+r(')',30)+')','min('+r('9px,',30)+'1px)')}",
     "7px|140px|20px|40px|300px|3px|0px|3px|9px|5px|8px|8px|45px|20px|40px|"
     "300px|300px|300px|0px|9px|240px|6px|1px"},
    {"math in other values",
     "()=>{const V=(p,...l)=>W('p{font-size:20px;line-height:30px}','<p>',d="
     ">l.map(v=>{const e=d.firstChild;e.style.cssText='';e.style.setProperty"
     "(p,v);return P(e,p)}).join('|'));return [V('opacity','calc(1/4)','calc"
     "(20% + 30%)'),V('flex','calc(1 + 1) 1 0px','1 calc(3) 5px','-1','1 1 -"
     "5px'),V('z-index','calc(5/2)','calc(-2*3)'),V('font-size','calc(100% +"
     " 4px)','max(1px,1.5rem)'),V('font-weight','calc(300 + 100)'),V('line-h"
     "eight','calc(1em + 5px)'),V('rotate','calc(1turn/4)'),V('tab-size','ca"
     "lc(2 + 2)'),V('transition-duration','calc(2*300ms)','min(1s,200ms)'),V"
     "('object-position','top 10px','10px left'),V('border-spacing','1em cal"
     "c(1em/4)'),V('border-top-left-radius','min(10px,4px)'),V('color','colo"
     "r-mix(in srgb,#fff calc(20% + 30%),#000)')].join('/')}",
     "0.25|0.5/2 1 0px|1 3 5px|0 1 auto|0 1 auto/3|-6/20px|24px/400/25px/90d"
     "eg/4/0.6s|0.2s/50% 50%|50% 50%/20px 5px/4px/rgb(128, 128, 128)"},
    {"many different sums",
     "()=>W([...Array(700)].map((_,i)=>'.k'+i+'{width:calc(100% - '+i/10+'px"
     ")}').join(''),'<p class=k0><p class=k400><p class=k690>',d=>[...d.chil"
     "dren].map(e=>e.offsetWidth)+'')",
     "300,260,231"},
    {"many container queries",
     "()=>W([...Array(120)].map((_,i)=>'@container n'+i+' (width>'+i+'px){.x"
     "'+i+'{width:'+(i+1)+'px}}').join('')+'.a{container-type:inline-size;co"
     "ntainer-name:'+[...Array(120)].map((_,i)=>'n'+i).join(' ')+'}','<div c"
     "lass=a>'+[...Array(120)].map((_,i)=>'<p class=x'+i+'></p>').join('')+'"
     "</div>',d=>[...d.firstChild.children].reduce((s,e)=>s+e.offsetWidth,0)"
     ")",
     "7260"},
    {"container units in a generated box",
     "()=>W('.b{container-type:inline-size;width:100px}.b::before{content:\""
     "\";display:block;height:50cqw;width:var(--w);--w:20cqw}@container (wid"
     "th:100px){.b::after{content:\"\";display:block;height:7px}}.c{--u:10cq"
     "w;width:var(--u)}','<div class=b><p class=c></p></div>',d=>d.firstChil"
     "d.offsetHeight+' '+getComputedStyle(d.firstChild,'::before').width+' '"
     "+d.querySelector('.c').offsetWidth)",
     "73 20px 10"},
    {"style queries",
     "()=>W('.a{--v:1;--w:a b;--e:;container:n/inline-size}'+['--v','--v: 1 "
     "','--v:2','--w:a b','--z','--e:','--z:initial','not (--v:2)','(--v:2) "
     "or (--w:a b)','color:red'].map((q,i)=>'@container style('+q+'){.b{--i'"
     "+i+':y}}').join('')+['not style(--v:1)','(width>1px) and style(--v:1)'"
     ",'n style(--v:1)','(width>1px) or style(color:red)','(width>1px) or (f"
     "oo)'].map((q,i)=>'@container '+q+'{.b{--j'+i+':y}}').join('')+'@contai"
     "ner style(--i0:y){.c{height:30px}}','<div class=a><div class=b><p clas"
     "s=c></p></div></div>',d=>{const b=d.querySelector('.b'),c=d.querySelec"
     "tor('.c'),s=getComputedStyle(b),n=(k,m)=>[...Array(m)].map((_,i)=>s.ge"
     "tPropertyValue(k+i)?1:0).join(''),r=[n('--i',10),n('--j',5),c.offsetHe"
     "ight];b.parentNode.style.setProperty('--v','2');r.push(n('--i',3),c.of"
     "fsetHeight);b.parentNode.className='';b.parentNode.removeAttribute('st"
     "yle');r.push(n('--i',3),c.offsetHeight);return r+''})",
     "1101011110,01100,30,101,30,000,0"},
    {"sheet syntax",
     "()=>{const G='#t{width:9px}',n='\\n';return ['<!--'+G+'-->','--> '+G,'"
     ".a{top:0};'+G,'.a{top:0};p{top:0}'+G,'.b{content:\"x'+n+';}'+G,'.b{con"
     "tent:\"x\\\\'+n+';}\"}'+G,'.b{background:url(a;b{c)}'+G,\".b{backgroun"
     "d:url(a'})}\"+G,'#t{w\\\\69 dth:9p\\\\78}','#t{width:9px;width:8px\\\\"
     "9}','#t{width:9px;w\\\\:idth:8px}','#t{width:9px;width:var(a)}','#t{wi"
     "dth:9px;width:\\\\31 0px}','#t{--w:\"\\\\69\";width:9px}'].map(c=>W(c,"
     "'<p id=t class=a>',d=>d.firstChild.offsetWidth==9?1:0)).join('')}",
     "11011111111111"},
    {"attribute fallback",
     "()=>W('span{font:20px monospace}#u::before{content:attr(data-z,\"abc\""
     ")}#v::before{content:\"[\" attr(data-x raw-string) \"]\" / \"no\"}#w::"
     "before{content:\"[abc]\"}','<span id=u></span><br><span id=v data-x=ab"
     "c></span><br><span id=w></span><br><span id=x>abc</span>',d=>{const w="
     "i=>d.querySelector(i).offsetWidth;return [w('#u')==w('#x'),Math.abs(w("
     "'#v')-w('#w'))<2]+''})",
     "true,true"},
    {"invalid later values",
     "()=>{const C=[['background-color','background:red;background:-ms-linea"
     "r-gradient(red,blue)','color'],['background-color','background:red;bac"
     "kground:green blue'],['transform','transform:none;transform:rotate(1de"
     "g) foo(2)'],['transform','transform:none;transform:scale(1px)'],['tran"
     "slate','translate:1px;translate:1px 2px 3%'],['cursor','cursor:pointer"
     ";cursor:url(a.png)'],['cursor','cursor:pointer;cursor:pointer,auto'],["
     "'tab-size','tab-size:3;tab-size:5%'],['will-change','will-change:trans"
     "form;will-change:a b'],['contain','contain:paint;contain:none paint'],"
     "['list-style-type','list-style:square;list-style:disc circle'],['outli"
     "ne-width','outline:7px solid;outline:1px 2px solid'],['border-top-widt"
     "h','border:7px solid;border:red blue'],['mix-blend-mode','mix-blend-mo"
     "de:multiply;mix-blend-mode:multiply screen'],['font-family','font-fami"
     "ly:monospace;font-family:a 1b'],['scroll-margin-top','scroll-margin-to"
     "p:7px;scroll-margin-top:5%'],['touch-action','touch-action:none;touch-"
     "action:pan-x none'],['content','content:\"q\";content:\"a\" 5']];const"
     " v=(p,c)=>W('#t'+(p=='content'?'::before':'')+'{'+c+'}','<p id=t></p>'"
     ",d=>getComputedStyle(d.firstChild,p=='content'?'::before':null).getPro"
     "pertyValue(p));return C.map(c=>v(c[0],c[1])==v(c[0],c[1].split(';')[0]"
     ")?1:0).join('')+' '+[['cursor','cursor:url(\"a,b.png\") 1 2,move'],['t"
     "ouch-action','touch-action:pan-y pinch-zoom'],['text-wrap','text-wrap:"
     "wrap balance'],['translate','translate:1px 2px 3px'],['scale','scale:1"
     " 2']].map(c=>v(c[0],c[1])==v(c[0],'')?0:1).join('')}",
     "111111111111111111 11111"},
    {"script sets an invalid value",
     "()=>W('','<p></p>',d=>{const s=d.firstChild.style,G={margin:'7px',bord"
     "erRadius:'7px',width:'7px',color:'red',background:'red',font:'12px ser"
     "if',transform:'scale(2)',zIndex:'7',outline:'1px solid red'};return Ob"
     "ject.keys(G).map(k=>{s[k]=G[k];const a=s[k];s[k]='NaNpx';const b=s[k];"
     "s[k]='x(NaN)';return a&&a==b&&a==s[k]?1:0}).join('')+' '+['flex:1','pl"
     "ace-items:center','scroll-margin:1px 2px'].map(c=>{s.cssText=c;return "
     "s.getPropertyValue(c.split(':')[0])})+' '+['boxSizing','font','writing"
     "Mode','noSuchThing'].map(k=>k in s?1:0).join('')})",
     "111111111 1 1 0%,center,1px 2px 1110"},
    /* Last: script sees a sheet with layers leave only at the next layout. */
    {"animations among transitions",
     "()=>{const N=d=>[...d.children].map(e=>P(e,'transition-duration','anim"
     "ation-name','animation-duration')).join('|'),c='.a{transition:color 1s"
     "}.b{animation:k 2s}.a{transition-duration:2s}.a.b{animation-duration:3"
     "s}@keyframes k{to{opacity:1}}',h='<p class=a></p><p class=b></p><p cla"
     "ss=\"a b\"></p>';return W(c,h,d=>{const s=st('.b{animation-name:j}p{tr"
     "ansition:none}.a.a.a{animation:m 5s}'),r=[N(d)];s.remove();r.push(N(d)"
     ");return r.join(' / ')})}",
     "2s ; m ; 5s|0s ; j ; 2s|2s ; m ; 5s / 2s ; none ; 0s|0s ; k ; 2s|2s ; "
     "k ; 3s"},
    {"language of a moved element",
     "()=>W(':lang(fr){color:red}:lang(en) b{color:blue}:lang(fr) i{color:li"
     "me}','<div id=q lang=fr><p><b>x</b><i>y</i></p></div><div id=r lang=en"
     "-GB></div>',d=>{const p=d.querySelector('p'),f=()=>[p,p.firstChild,p.l"
     "astChild].map(e=>P(e,'color')).join(),r=[f()];d.lastChild.append(p);r."
     "push(f());p.lang='fr';r.push(f());d.lastChild.lang='fr';p.removeAttrib"
     "ute('lang');r.push(f());return r.join('|')})",
     "rgb(255, 0, 0),rgb(255, 0, 0),rgb(0, 255, 0)|rgb(0, 0, 0),rgb(0, 0, 25"
     "5),rgb(0, 0, 0)|rgb(255, 0, 0),rgb(0, 0, 255),rgb(0, 255, 0)|rgb(255, "
     "0, 0),rgb(255, 0, 0),rgb(0, 255, 0)"},
    {"attribute values and case",
     "()=>W('i[type=A]{color:red}i[dir=RTL]{width:1px}i[class=Q]{color:blue}"
     "i[data-type=A]{color:blue}i[HTTP-equiv=A]{height:2px}i[title=A]{color:"
     "lime}i[type=A s]{color:blue}i{display:block}','<i type=a></i><i dir=rt"
     "l></i><i class=q></i><i data-type=a></i><i http-equiv=a></i><i title=a"
     "></i><i accept-charset=a rel=b></i>',d=>[...d.children].map(e=>P(e,'co"
     "lor','width','height')).join('|')+[...d.querySelectorAll('[REL=B],[acc"
     "ept-charset=A],[style=A],[title=A]')].length)",
     "rgb(255, 0, 0) ; 300px ; 0px|rgb(0, 0, 0) ; 1px ; 0px|rgb(0, 0, 0) ; 3"
     "00px ; 0px|rgb(0, 0, 0) ; 300px ; 0px|rgb(0, 0, 0) ; 300px ; 2px|rgb(0"
     ", 0, 0) ; 300px ; 0px|rgb(0, 0, 0) ; 300px ; 0px1"},
    {"frames of the page",
     "()=>{const n=length,d=H('<div><iframe name=f1></iframe><p></p></div>')"
     ",r=[length-n],p=d.lastChild,s=p.attachShadow({mode:'open'});s.innerHTM"
     "L='<iframe></iframe><b></b>';r.push(length-n);const f=document.createE"
     "lement('iframe');p.append(f);r.push(length-n);s.append(f);r.push(lengt"
     "h-n);d.append(f);r.push(length-n);d.firstChild.remove();r.push(length-"
     "n,typeof window.f1);d.remove();r.push(length-n);return r.join()}",
     "1,1,2,1,2,1,undefined,0"},
    {"focus inside a slotted element",
     "()=>{const s=st(''),d=H('<div><p><input></p></div>'),r=d.attachShadow("
     "{mode:'open'});r.innerHTML='<style>::slotted(p:focus-within){color:red"
     "}::slotted(p){color:blue}</style><slot></slot>';const p=d.firstChild,f"
     "=()=>P(p,'color'),o=[f()];p.firstChild.focus();o.push(f());p.append('x"
     "');o.push(f());p.firstChild.blur();o.push(f());s.remove();return o.joi"
     "n('|')}",
     "rgb(0, 0, 255)|rgb(255, 0, 0)|rgb(255, 0, 0)|rgb(0, 0, 255)"},
    {"positioned children of one box",
     "()=>W('.o{position:relative;height:100px;padding:10px}.o i,.p i{positi"
     "on:absolute;top:10%;height:50%;width:9px}.p{height:40px}.h{position:re"
     "lative}.h i{position:absolute;bottom:0;height:20%;width:4px}','<div cl"
     "ass=o><i></i><i></i><div class=p><i></i></div></div><div class=h><div "
     "style=\"height:30px\"></div><i></i><i></i></div>')",
     "0 0 300 120|10 12 9 60|10 12 9 60|10 10 280 40|10 12 9 60|0 120 300 30"
     "|0 120 300 30|0 144 4 6|0 144 4 6"},
    {"revert-layer",
     "()=>W('@layer a,b,c;@layer a{.a{color:green;margin:7px}.b,.x.x{color:g"
     "reen}.d{color:green;display:flex}.e{--c:green;tab-size:3}.f{font-size:"
     "30px;width:2em}}@layer b{.a{margin:9px;color:red;color:revert-layer}.d"
     "{color:red;display:grid}.d{all:revert-layer;width:50px}}@layer c{.a{ma"
     "rgin:revert-layer}}.b{color:red}.b{color:revert-layer}.c{color:green;w"
     "idth:30px}.e{--c:red;color:var(--c);tab-size:5}.e.e{--c:revert-layer;t"
     "ab-size:revert-layer}.f{font-size:10px;width:3em}.f.f{font-size:revert"
     "-layer;height:2em}'+[...Array(200)].map((_,i)=>'.m'+i+'{color:red}.m'+"
     "i+'{color:revert-layer}').join(''),'<p class=a></p><p class=b></p><p c"
     "lass=c style=\"color:red;color:revert-layer;width:revert-layer\"></p><"
     "p class=d></p><p class=e></p><p class=f></p><p class=\"x m199\"></p>',"
     "d=>{const e=d.children;return [P(e[0],'color','margin-top'),P(e[1],'co"
     "lor'),P(e[2],'color','width'),P(e[3],'color','display','width'),P(e[4]"
     ",'color','tab-size'),P(e[5],'font-size','width','height'),P(e[6],'colo"
     "r')].join('|')})",
     "rgb(0, 128, 0) ; 9px|rgb(0, 128, 0)|rgb(0, 128, 0) ; 30px|rgb(0, 128, "
     "0) ; flex ; 50px|rgb(0, 128, 0) ; 3|30px ; 90px ; 60px|rgb(0, 128, 0)"},
    {"tables with short first rows",
     "()=>['<tr></tr><tr><td style=width:50px>A<td>B</tr>','<tr></tr><tr><td"
     " colspan=10>A</tr><tr><td>A<td>B</tr>','<tr></tr><tr></tr>','<tr><td>A"
     "</tr><tr><td>A<td>B</tr>','<thead><tr></tr></thead><tr><td style=width"
     ":30%>A<td>B</tr>'].map(t=>W('table{table-layout:fixed;width:200px}td{p"
     "adding:0}','<table cellspacing=0>'+t+'</table>',d=>[...d.querySelector"
     "All('td')].map(e=>e.offsetWidth)+'')).join('|')",
     "100,100|200,20,20||100,100,100|100,100"},
    {"sticky percentages in a scroller",
     "()=>['top:10%','top:calc(10% + 5px)','top:7px','top:20%;margin:3px 0']"
     ".flatMap(c=>['','padding:20px 0;'].flatMap(q=>['<div class=k>h</div><d"
     "iv class=t></div>','<table cellspacing=0><thead class=k><tr><td>h</the"
     "ad><tr><td><div class=t></div></table>'].map(h=>W('.s{height:100px;ove"
     "rflow:auto;'+q+'}.k{position:sticky;height:10px;'+c+'}.t{height:600px}"
     "td{padding:0}','<div class=s>'+h+'</div>',d=>{const s=d.firstChild;s.s"
     "crollTop=200;return d.querySelector('.k').getBoundingClientRect().top-"
     "s.getBoundingClientRect().top})))).join()",
     "10,10,30,30,15,15,35,35,7,7,27,27,20,20,40,40"},
    {"no space after a function",
     "()=>[['background','rgb(1,2,3)url(x.png)','background-color'],['backgr"
     "ound','rgb(1,2,3)no-repeat','background-color'],['outline','rgb(1,2,3)"
     "solid 1px','outline-color'],['border','rgb(1,2,3)1px solid','border-to"
     "p-color'],['border-color','rgb(1,2,3)rgb(4,5,6)','border-right-color']"
     ",['color','rgb(1,2,3)x','color'],['background','url(x.png)rgb(1,2,3)',"
     "'background-color']].map(a=>W('.a{color:red;'+a[0]+':'+a[1]+'}','<p cl"
     "ass=a>',d=>P(d.firstChild,a[2]))).join('|')",
     "rgb(1, 2, 3)|rgb(1, 2, 3)|rgb(1, 2, 3)|rgb(1, 2, 3)|rgb(4, 5, 6)|rgb(2"
     "55, 0, 0)|rgb(1, 2, 3)"},
    {"long and large numbers",
     "()=>['min(1e400px,5px)','min(10px,1e999px)','calc('+'0'.repeat(70)+'5p"
     "x + 5px)','calc(1.'+'0'.repeat(75)+'px + 5px)','max('+'9'.repeat(80)+'"
     "e-79px,1px)','calc(0.'+'0'.repeat(45)+'1e47px)','calc(1e1px)','calc(1."
     "px)','calc(+.5px*4)'].map(v=>W('.a{width:'+v+'}','<div style=width:200"
     "px><p class=a></div>',d=>d.querySelector('p').offsetWidth)).join()",
     "5,10,10,6,10,10,10,200,2"},
    {"motion values with comments",
     "()=>['animation:\"none\" 10s infinite','animation-name:foo,\"none\"','"
     "animation:\"a/*b\" 3s','animation:/*c*/\"a/*b\" 4s','animation:foo 2s/"
     "**/','animation:1s 2s 3s/**/','transition:color 2s /* c */','transitio"
     "n:color 2s x y/**/'].flatMap(c=>[0,1].map(i=>W('@keyframes foo{to{widt"
     "h:9px}}@keyframes none{to{width:9px}}.a{animation:foo 5s;transition:to"
     "p 5s}'+(i?'':'.a{'+c+'}'),'<p class=a'+(i?\" style='\"+c+\"'\":'')+'>"
     "',d=>P(d.firstChild,...(c[0]=='a'?['animation-name','animation-duratio"
     "n']:['transition-property','transition-duration']))))).join('|')",
     "\"none\" ; 10s|\"none\" ; 10s|foo, \"none\" ; 5s|foo, \"none\" ; 5s|a/"
     "*b ; 3s|a/*b ; 3s|a/*b ; 4s|a/*b ; 4s|foo ; 2s|foo ; 2s|foo ; 5s|foo ;"
     " 5s|color ; 2s|color ; 2s|top ; 5s|top ; 5s"},
    {"rule properties beside strings",
     "()=>[['--f:\"I\";--a:1;--b:2','--a'],['--x:\"q;--y:3\";color:red','--y"
     "'],['--x:{a:b;--y:3}','--y'],['--x:(a;--y:3)','--y'],['--x:);--y:(a;--"
     "z:1)','--z'],['--x:url(a));--y:(a;--z:1)','--z'],['--x:url(a;--y:1);--"
     "b:2','--y'],['--x:\"a\\\\\";--y:3\";--z:1','--y'],['--f:\"x\";--y:3 !i"
     "mportant;--z:rgb(1,2,3)','--z']].map(a=>W('.a{}','',()=>{const s=docum"
     "ent.styleSheets[document.styleSheets.length-1].cssRules[0].style;s.css"
     "Text=a[0];s.setProperty(a[1],'9');return s.cssText})).join('|')",
     "--f: \"I\"; --a: 9; --b: 2;|--x: \"q;--y:3\"; color: red; --y: 9;|--x:"
     " {a:b;--y:3}; --y: 9;|--x: (a;--y:3); --y: 9;|--x: ); --y: (a;--z:1); "
     "--z: 9;|--x: url(a)); --y: (a;--z:1); --z: 9;|--x: url(a;--y:1); --b: "
     "2; --y: 9;|--x: \"a\\\";--y:3\"; --z: 1; --y: 9;|--f: \"x\"; --z: 9; -"
     "-y: 3 !important;"},
    {"over-padded border-box sticky scrollport",
     "()=>W('.s{box-sizing:border-box;height:20px;padding:15px 0;overflow:au"
     "to}.k{position:sticky;height:10px;top:50%}.t{height:200px}','<div clas"
     "s=s><div class=k>h</div><div class=t></div></div>',d=>{const s=d.first"
     "Child;s.scrollTop=100;return d.querySelector('.k').getBoundingClientRe"
     "ct().top-s.getBoundingClientRect().top})",
     "15"},
};
