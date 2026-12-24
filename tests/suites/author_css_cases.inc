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
};
