# 暮らす遊び (VoxelWorld) の便利機能: 調べた Mod と、取り入れた仕組み

Minecraft 1.20.1 の Mod のうち、遊びやすくする物を 1 つずつ、配布ページと公開ソースで調べた記録。
**コード・文章・絵・名前は使っていない。** 仕組みを自分の言葉に直し、この Engine の決まりの上に作り直した。

- 入れた 37 / 後で 17 / 入れない 46 (付与・村人・実績など、元になる遊びがまだ無い物や、効果の小さい物)。
- 「入れた」は、その Mod の全部ではなく、右に書いた所だけ。
- ライセンスは調べた時の表示。All Rights Reserved、非営利、改変禁止の物は、公開ソースがあっても考え方だけを見た。
- Xaero の地図 2 つと Visual Keybinder は、読めるソースが無かった。動きの説明は配布ページから。
- 数値や内部の動きの詳しい記録は、作業用のメモにある (Repository には入れていない)。

## 持ち物・容れ物・レシピ

| Mod | 何をするか | 価値 | この Engine では | ライセンス |
|---|---|---|---|---|
| [Mouse Tweaks](https://modrinth.com/mod/mouse-tweaks) ([ソース](https://github.com/YaLTeR/MouseTweaks)) | 枠の上でのドラッグとホイールで、まとめて配る・集める・別の容器へ送る操作を足す。 | 高 | **入れた**: 引きずって配る、Shift でなぞって移す、ホイールで 1 つずつ | BSD-3-Clause |
| [Inventory Profiles Next](https://modrinth.com/mod/inventory-profiles-next) ([ソース](https://codeberg.org/Inventory-Profiles-Next-Mod/IPN)) | 整頓、チェストとの一括移動、道具と物の自動補充、枠の固定、装備の組の切り替え。クライアントだけで動く。 | 高 | **入れた**: 並べ替え、同じ物をしまう、使い切った物の補充、マスの固定 | AGPL-3.0 |
| [Crafting Tweaks](https://modrinth.com/mod/crafting-tweaks) ([ソース](https://github.com/TwelveIterations/CraftingTweaks)) | 作業台の材料枠に、回す・均す・片付ける、のボタンとキーを足す。圧縮と一括作成もある。 | 高 | **入れた**: まとめて作る、閉じると材料が戻る | All Rights Reserved |
| [Crafting on a Stick](https://modrinth.com/mod/crafting-on-a-stick) ([ソース](https://github.com/OfekN-mods/crafting-on-a-stick)) | 作業台・砥石・石切台・鍛冶台・金床などを、置かずに手に持って使う道具にする。 | 中 | 入れない | リポジトリは GPL-3.0、Modrinth の表記は All Rights Reserved |
| [Polymorph](https://modrinth.com/mod/polymorph) ([ソース](https://github.com/illusivesoulworks/polymorph)) | 同じ並びで複数の完成品が作れる時、選べるようにする。 | 中 | 入れない | LGPL-3.0-or-later |
| [Shulker Box Tooltip](https://modrinth.com/mod/shulkerboxtooltip) ([ソース](https://github.com/MisterPeModder/ShulkerBoxTooltip)) | 中身を持つ箱を指した時、説明欄に中身を絵で出す。 | 中 | 入れない | MIT |
| [Smooth Swapping](https://modrinth.com/mod/smooth-swapping) ([ソース](https://github.com/Schauweg/Smooth-Swapping)) | 枠の間で物が動いた時、絵が滑って移動する。見た目だけでクライアント専用。 | 中 | 後で: 移した物が滑って動く | LGPL-3.0 |
| [Item Zoomer](https://modrinth.com/mod/itemzoomer) ([ソース](https://github.com/iMeeTake/ItemZoomer)) | 指した品を、持ち物画面の左の空き場所に大きく描き、少し待つと説明も出す。 | 低 | 入れない | MIT |
| [Cosmetic Armor Reworked](https://www.curseforge.com/minecraft/mc-mods/cosmetic-armor-reworked) ([ソース](https://github.com/zlainsama/CosmeticArmorReworked)) | 防具を「効果用」と「見た目用」の 2 組着けられる。部位ごとに隠す事もできる。 | 低〜中 | 入れない | Minecraft Mod Public License 1.0.1 |
| [Easy Anvils](https://modrinth.com/mod/easy-anvils) ([ソース](https://github.com/Fuzss/easyanvils)) | 金床の費用の決まりを緩め、画面を閉じても中の物が残るようにする。 | 中 | 入れない | MPL-2.0 |
| [Easy Magic](https://modrinth.com/mod/easy-magic) ([ソース](https://github.com/Fuzss/easymagic)) | 付与台に物が残り、候補の引き直しと、何が付くかの表示ができる。 | 低 | 入れない | MPL-2.0 |
| [Enchanting Infuser](https://modrinth.com/mod/enchanting-infuser) ([ソース](https://github.com/Fuzss/enchantinginfuser)) | 運に頼らず、付けたい効果と段を選んで代価を払う台。普通と上位の 2 種。 | 低〜中 | 入れない | MPL-2.0 |
| [Visual Workbench](https://modrinth.com/mod/visual-workbench) ([ソース](https://github.com/Fuzss/visualworkbench)) | 作業台に置いた材料が、画面を閉じても残り、台の上に見える。 | 高 | **入れた**: 材料を失わない所だけ (閉じると持ち物へ戻る) | MPL-2.0 |
| [Trading Post](https://modrinth.com/mod/trading-post) ([ソース](https://github.com/Fuzss/tradingpost)) | 近くの商人全員の取引を 1 つの画面にまとめる台。 | 低 | 入れない | MPL-2.0 |
| [Controlling](https://modrinth.com/mod/controlling) ([ソース](https://github.com/jaredlll08/Controlling)) | キー設定画面に、検索・並べ替え・「未割り当てだけ」「重複だけ」表示・空きキー一覧を足す。 | 中 | 入れない | MIT |
| [Searchables](https://modrinth.com/mod/searchables) ([ソース](https://github.com/jaredlll08/searchables)) | 検索欄の共通部品。「項目名:値」で絞り込み、入力候補を出す（Controlling が使用）。 | 中 | 後で: 検索の欄 | MIT |
| [Cooking for Blockheads](https://modrinth.com/mod/cooking-for-blockheads) ([ソース](https://github.com/TwelveIterations/CookingForBlockheads)) | つながった台所ブロック（棚・冷蔵庫・かまど等）の中身を材料として、「今作れる料理」の一覧から直接作れる。 | 高 | **入れた**: 近くのチェストの中身を材料にする (仕組みの考えだけ) | All Rights Reserved |
| [Storage Drawers](https://modrinth.com/mod/storagedrawers) ([ソース](https://github.com/jaquadro/StorageDrawers)) | 1区画に1種類を大量に入れる引き出し。前面に中身と数が見え、画面を開かずに出し入れする。 | 高 | 後で: 1 種類を大量にしまう棚 | MIT |
| [JEI (Just Enough Items)](https://modrinth.com/mod/jei) ([ソース](https://github.com/mezz/JustEnoughItems)) | 全アイテムの一覧と検索、「作り方」「使い道」の表示、ボタン1つで材料をクラフト欄へ並べる。 | 高 | **入れた**: レシピの一覧と、押すと並ぶ材料 | MIT |
| [EMI](https://modrinth.com/mod/emi) ([ソース](https://github.com/emilyploszaj/emi)) | JEI と同じ役割に加え、「今作れる物」一覧、レシピ付きのお気に入り、材料を最後まで分解した合計表。 | 高 | **入れた**: 「今作れる物」と作れる数、足りない物 | MIT |
| [Tom's Simple Storage](https://modrinth.com/mod/toms-storage) ([ソース](https://github.com/tom5454/Toms-Storage)) | 隣り合うチェストを1つの大きな倉庫として扱い、端末から検索・出し入れ・クラフトする。 | 中〜高 | **入れた**: 近くのチェストをまとめて材料・しまい先にする所だけ | MIT |
| [Great Scrollable Tooltips](https://modrinth.com/mod/great-scrollable-tooltips) ([ソース](https://github.com/flowerinsnowdh/GreatScrollableTooltips)) | 画面に収まらない長い説明文を、ホイールやキーで動かして読む。 | 低〜中 | 入れない | MPL-2.0 |
| [Immersive Hotbar](https://modrinth.com/mod/immersive-hotbar) ([ソース](https://github.com/DerpDerpling/Immersive-Hotbar)) | ホットバーの品が拾得・使用・設置で弾み、選択枠が滑って動く。 | 中 | 後で: 手元の列の動き | MIT |
| [Distraction Free Recipes](https://modrinth.com/mod/distraction-free-recipes) ([ソース](https://github.com/txnimc/DistractionFreeRecipes)) | レシピ一覧の品の列を、検索欄に何か打つまで隠す。 | 中 | **入れた**: レシピ欄は作る画面でだけ出す | LicenseRef-Tonis-MMC-License |

## 画面の表示

| Mod | 何をするか | 価値 | この Engine では | ライセンス |
|---|---|---|---|---|
| [Jade](https://modrinth.com/mod/jade) ([ソース](https://github.com/Snownee/Jade)) | 見ているブロック・生き物の名前、適した道具と採れるか、箱の中身、かまどの進み、体力などを画面上に小さな箱で出す。 | 高 | **入れた**: 見ている物の箱: 名前、道具、かまどの進み、チェストの中身 (考えだけ) | CC-BY-NC-SA-4.0 |
| [AppleSkin](https://modrinth.com/mod/appleskin) ([ソース](https://github.com/squeek502/AppleSkin)) | 隠れた満腹度(飽和)と疲労を満腹バーに重ね、手に持った食べ物で空腹・満腹度・体力がどれだけ戻るかを点滅で予告する。食べ物の説明欄にも回復量の絵を出す。 | 高 | **入れた**: 食べた後の空腹を点滅で見せる | Unlicense |
| [BetterF3](https://modrinth.com/mod/betterf3) ([ソース](https://github.com/TreyRuffy/BetterF3)) | 開発者向けの情報画面を、色つき・項目ごとに出し入れできる読みやすい画面に置き換える。 | 中 | **入れた**: 座標と時刻だけを隅に出す | MIT |
| [Equipment Compare](https://modrinth.com/mod/equipment-compare) ([ソース](https://github.com/AHilyard/EquipmentCompare)) | 装備にカーソルを当ててキーを押すと、今着けている同じ部位の装備の説明を隣に並べる。 | 中 | 入れない | CC BY-NC-ND 4.0 |
| [Legendary Tooltips](https://modrinth.com/mod/legendary-tooltips) ([ソース](https://github.com/AHilyard/LegendaryTooltips)) | 説明箱を希少度の色の枠・影・題名の下線・飾り枠・回る立体モデルで飾る。 | 中 | 入れない | CC BY-NC-ND 4.0 |
| [Item Borders](https://modrinth.com/mod/item-borders) ([ソース](https://github.com/AHilyard/ItemBorders)) | 持ち物欄とホットバーの升に、品の希少度の色で縁を付ける。 | 中 | 入れない | CC BY-NC-ND 4.0 |
| [Highlighter](https://modrinth.com/mod/item-highlighter) ([ソース](https://github.com/AHilyard/Highlighter)) | 新しく拾った品の升に小さな印を付ける。 | 高 | **入れた**: 新しく拾った物の印 (考えだけ) | CC BY-NC-ND 4.0 |
| [Item Descriptions](https://modrinth.com/mod/item-descriptions) ([ソース](https://github.com/cassiancc/Item-Descriptions)) | Ctrl を押しながらカーソルを当てると、品・ブロック・生き物・効果の短い説明を出す。 | 中 | **入れた**: 持ち物の説明欄 (速さ・強さ・燃料) | MIT |
| [Enchantment Descriptions](https://modrinth.com/mod/enchantment-descriptions) ([ソース](https://github.com/Darkhax-Minecraft/Enchantment-Descriptions)) | 付与された強化(エンチャント)の名前の下に、効果の説明を 1 行足す。 | 低 | 入れない | LGPL-2.1-only |
| [Damage Indicator (JeremySeq's Damage Indicator)](https://modrinth.com/mod/jeremyseqs-damage-indicator) ([ソース](https://github.com/JeremySeq/DamageIndicators)) | 攻撃された方向の矢印、与えた傷の数字、当たった印、生き物の体力の文字を出す。 | 高 | **入れた**: 痛みの来た向きと、当たった印 | MIT |
| [Overflowing Bars](https://modrinth.com/mod/overflowing-bars) ([ソース](https://github.com/Fuzss/overflowingbars)) | 体力・防具が 20 を超えても段を増やさず、1 段に色違いで重ね、左に「x3」のような段数を出す。 | 低 | 入れない | MPL-2.0 |
| [Colorful Hearts](https://modrinth.com/mod/colorful-hearts) ([ソース](https://github.com/Terrails/colorful-hearts)) | 11 とほぼ同じ悩みを、段ごとに違う色で解く。 | 低 | 入れない | MIT |
| [Stylish Effects](https://modrinth.com/mod/stylish-effects) ([ソース](https://github.com/Fuzss/stylisheffects)) | かかっている効果(毒・再生など)を小さな札で並べ、残り時間と強さを出す。どの持ち物画面でも見える。 | 中 | 入れない | MPL-2.0 |
| [Status Effect Bars](https://modrinth.com/mod/status-effect-bars) ([ソース](https://github.com/A5b84/status-effect-bars)) | 効果の絵の下に、残り時間を示す細い棒を足す。 | 中 | 入れない | LGPL-3.0-only |
| [ExpCounter (EXP Counter)](https://modrinth.com/mod/exp-counter) ([ソース](https://github.com/Mars-The-Planet/EXP-Counter)) | 経験値の棒の近くに「今の値/次までの値」と合計を数字で出す。 | 低 | 入れない | MIT |
| [Better Advancements](https://modrinth.com/mod/better-advancements) ([ソース](https://github.com/way2muchnoise/BetterAdvancements)) | 実績画面を画面いっぱいに広げ、足りない条件を一覧で見せる。 | 中 | 入れない | Don't Be a Jerk |
| [Advancement Plaques](https://modrinth.com/mod/advancement-plaques) ([ソース](https://github.com/AHilyard/AdvancementPlaques)) | 実績達成の知らせを、右上の小さな札でなく画面上中央の大きな札にする。 | 中 | 入れない | CC BY-NC-ND 4.0 |
| [Raised](https://modrinth.com/mod/raised) ([ソース](https://github.com/yurisuika/Raised)) | ホットバーや体力などを少し持ち上げたり、画面の部品ごとにずらしたりする。 | 高 | 後で: 表示の位置の調整 | LGPL-3.0-or-later |
| [Food Effect Tooltips](https://modrinth.com/mod/food-effect-tooltips-forge) ([ソース](https://github.com/Suel-ki/FoodEffectTooltips-Forge)) | 食べると付く効果を、食べ物の説明欄に出す。 | 中 | 入れない | LGPL-3.0-only |
| [More Overlays (明るさ表示)](https://modrinth.com/mod/more-overlays-updated) ([ソース](https://github.com/r8420/MoreOverlays-updated)) | 敵が湧く床に × 印(または明るさの数字)を出す。チャンク境界の線もある。 | 高 | **入れた**: 影が出る床の色分け | MIT |
| [Dynamic Crosshair](https://modrinth.com/mod/dynamiccrosshair) ([ソース](https://github.com/Crendgrim/DynamicCrosshair)) | 照準の形を状況で変え、狙う物が無い時は消す。 | 中 | **入れた**: 見ている物の箱に、道具が合うかを ○ × で出す | LGPL-3.0-only |
| [Highlight (ブロックの枠線)](https://modrinth.com/mod/highlight) ([ソース](https://github.com/Resourceful-Bees/Highlight)) | 看板・線路・壁の松明・頭・書見台などの選択枠を、箱でなく見た目に沿った線にする。 | 低〜中 | **入れた**: 選んだブロックの枠 | MIT |
| [Traveler's Titles](https://modrinth.com/mod/travelers-titles) ([ソース](https://github.com/YUNG-GANG/Travelers-Titles)) | 新しい地形や世界に入ると、画面中央に大きく名前を出し、音を鳴らす。 | 高 | **入れた**: 土地の名前。最近の 5 つは出さない | LGPL-3.0-only |
| [World Play Time](https://modrinth.com/mod/world-play-time) ([ソース](https://github.com/Khajiitos/WorldPlayTime)) | 世界を選ぶ画面に、その世界で遊んだ時間を出す。 | 中 | **入れた**: 世界の一覧に遊んだ時間 | MIT |
| [Just Enough Resources](https://modrinth.com/mod/just-enough-resources-jer) ([ソース](https://github.com/way2muchnoise/JustEnoughResources)) | 品の一覧 (JEI) から「どの高さで掘れるか」「どの敵が何を落とすか」「宝箱に何が入るか」「村人の取引」を引けるようにする。 | 高 | **入れた**: その物がどのブロックから採れるか (決まりから逆引き) | Don't Be a Jerk |

## ブロック・道具・戦い

| Mod | 何をするか | 価値 | この Engine では | ライセンス |
|---|---|---|---|---|
| [Veinminer](https://modrinth.com/mod/veinminer) ([ソース](https://github.com/MiraculixxT/Veinminer)) | 鉱石を 1 個掘ると、つながった同じ鉱石をまとめて掘る。 | 高 | **入れた**: つながった同じ物をまとめて掘る | AGPL-3.0-only |
| [Harvest with Ease](https://modrinth.com/mod/harvest-with-ease) ([ソース](https://github.com/crystal-nest/harvest-with-ease)) | 実った作物を右クリックすると、収穫して植え直した状態に戻す。 | 高 | **入れた**: 実った麦を使うと、刈って植え直す | 1.20.1 ブランチの LICENSE は GPLv3 |
| [Construction Wand](https://modrinth.com/mod/construction-wand) ([ソース](https://github.com/Theta-Dev/ConstructionWand)) | 杖で面をクリックすると、その面の上に同じブロックを一層まとめて置く。取り消しもできる。 | 高 | **入れた**: 面に沿ってまとめて置く、予定の枠、取り消し | MIT |
| [Bridging Mod](https://modrinth.com/mod/bridging-mod) ([ソース](https://github.com/squeeglii/BridgingMod)) | 足場の端に立って空を見たまま、足元の先へブロックを置ける。 | 高 | **入れた**: 足元の先へ置く | MIT |
| [Carry On](https://modrinth.com/mod/carry-on) ([ソース](https://github.com/Tschipp/CarryOn)) | チェストや炉を中身ごと持ち上げて運ぶ。動物も運べる。 | 高 | **入れた**: チェスト・かまどを中身ごと持ち上げる | LGPL-3.0 |
| [KleeSlabs](https://modrinth.com/mod/kleeslabs) ([ソース](https://github.com/TwelveIterations/KleeSlabs)) | 2 枚重ねのハーフブロックを、見ている側の半分だけ壊す。 | 中 | 後で: 重ねたスラブの片方だけ壊す | All Rights Reserved |
| [Leaves Be Gone](https://modrinth.com/mod/leaves-be-gone) ([ソース](https://github.com/Fuzss/leavesbegone)) | 木を切った後、葉がすぐ消える。 | 高 | **入れた**: 幹を失った葉がすぐ散る | MPL-2.0 |
| [Clumps](https://modrinth.com/mod/clumps) ([ソース](https://github.com/jaredlll08/Clumps)) | 近くの経験値の玉を 1 個にまとめて軽くする。 | 低 | 入れない | MIT |
| [Get It Together, Drops!](https://modrinth.com/mod/get-it-together-drops) ([ソース](https://github.com/bl4ckscor3/GetItTogetherDrops)) | 落ちた品がまとまる距離を広げる。 | 高 | **入れた**: 落ちた同じ物をまとめる | MIT |
| [Clear Despawn](https://modrinth.com/mod/cleardespawn) ([ソース](https://github.com/StrikerRockers-Mods/ClearDespawn)) | 消える直前の落ちた品を点滅させる。 | 高 | **入れた**: 消える前の点滅 | MIT |
| [Despawn Tweaks](https://modrinth.com/mod/despawn-tweaks) ([ソース](https://github.com/txnimc/DespawnTweaks)) | 品を拾った敵がいつまでも消えずにたまるのを防ぐ。 | 中 | 入れない | LGPL-3.0 |
| [Torchmaster](https://modrinth.com/mod/torchmaster) ([ソース](https://github.com/Xalcon/TorchMaster)) | 大きな松明 1 本で、広い範囲の敵の湧きを止める。動物を止める灯り、自動で周りを照らす灯りもある。 | 高 | 後で: 広い範囲で影を出さない明かり | MIT |
| [Grass Seeds](https://modrinth.com/mod/grass-seeds) ([ソース](https://github.com/Serilum/Grass-Seeds)) | 種で土を草の土に変え、さらに草を生やす。 | 中 | 入れない | All Rights Reserved |
| [Always Eat](https://www.curseforge.com/minecraft/mc-mods/alwayseat) ([ソース](https://github.com/suppergerrie2/AlwaysEat)) | 満腹でも食べられる。 | 中 | 入れない | GPLv3 |
| [Farming for Blockheads](https://modrinth.com/mod/farming-for-blockheads) ([ソース](https://github.com/TwelveIterations/FarmingForBlockheads)) | 種や苗の店、えさ箱、卵の巣、畑の肥料。 | 中 | 入れない | All Rights Reserved |
| [Passive Shield](https://modrinth.com/mod/passive-shield) ([ソース](https://github.com/Serilum/Passive-Shield)) | 盾を持っているだけで被害を減らし、使わない時は盾を画面から隠す。 | 低〜中 | 入れない | All Rights Reserved |
| [No Animal Tempt Delay](https://modrinth.com/mod/no-animal-tempt-delay) ([ソース](https://github.com/Serilum/No-Animal-Tempt-Delay)) | えさで動物を引く時の休み時間をなくす。 | 低 | 入れない | All Rights Reserved |
| [Friendly Fire](https://modrinth.com/mod/friendly-fire) ([ソース](https://github.com/Darkhax-Minecraft/Friendly-Fire)) | 自分のペットや子どもの動物を間違って傷つけないようにする。 | 中 | 入れない | LGPL-2.1 |
| [Better Beacon Placement](https://modrinth.com/mod/better-beacon-placement) ([ソース](https://github.com/Serilum/Better-Beacon-Placement)) | ビーコンを鉱物ブロックで右クリックすると、土台を自動で組む。 | 低 | 入れない | All Rights Reserved |
| [Connectible Chains](https://modrinth.com/mod/connectiblechains) ([ソース](https://github.com/legoatoom/ConnectibleChains)) | 柵と柵の間に、たるんだ鎖を張る飾り。 | 低 | 入れない | LGPL-3.0 |
| [Diagonal Fences](https://modrinth.com/mod/diagonal-fences) ([ソース](https://github.com/Fuzss/diagonalfences)) | 柵が斜めの隣ともつながる。 | 低 | 入れない | 両方とも MPL-2.0 |
| [Snappy Blocks](https://www.curseforge.com/minecraft/mc-mods/snappy-blocks) ([ソース](https://github.com/ProfetGit/snappy-blocks)) | 置く・掘る・壊す・拾うに短い動きを付ける。見た目だけ。 | 中〜高 | 入れない | All rights reserved |
| [Better Combat(QoL の所だけ)](https://modrinth.com/mod/better-combat) ([ソース](https://github.com/ZsoltMolnarrr/BetterCombat)) | 照準がずれていても、振った範囲の敵に当たる。 | 高 | **入れた**: 草ごしにたたける、押し続けられる、敵が先 | 1.20.1 ブランチの LICENSE は GPLv3 |
| [Transmog](https://modrinth.com/mod/transmog) ([ソース](https://github.com/Hidoni/Transmog)) | 道具や防具の見た目だけを別の品に変える。性能はそのまま。 | 中 | 入れない | MIT |

## 移動・地図・設定

| Mod | 何をするか | 価値 | この Engine では | ライセンス |
|---|---|---|---|---|
| [Waystones](https://www.curseforge.com/minecraft/mc-mods/waystones) ([ソース](https://github.com/TwelveIterations/Waystones)) | 石碑ブロックに触れると行き先として登録され、登録済みの石碑どうしで瞬間移動できる。持ち歩き用の石や使い捨ての巻物もある。 | 高 | 後で: 石碑で移動 | All Rights Reserved |
| [Corpse](https://modrinth.com/mod/corpse) ([ソース](https://github.com/henkelmax/corpse)) | 死ぬとアイテムが散らばらず、その場に残る死体の中に全部入る。過去の死亡も一覧で見られる。 | 高 | **入れた**: 死んだ所に荷物が残り、元のマスへ戻る (考えだけ) | All Rights Reserved |
| [Explorer's Compass](https://modrinth.com/mod/explorers-compass) ([ソース](https://github.com/MattCzyr/ExplorersCompass)) | 建造物の種類を選ぶと、いちばん近い物を探して針が指す。 | 中 | 入れない | CC BY-NC-SA 4.0 |
| [Nature's Compass](https://modrinth.com/mod/natures-compass) ([ソース](https://github.com/MattCzyr/NaturesCompass)) | バイオームを選ぶと、近い場所を探して針が指す。 | 中 | 後で: 土地を探す | CC BY-NC-SA 4.0 |
| [Traveler's Compass](https://modrinth.com/mod/travelers-compass) ([ソース](https://github.com/0Templ/TravelersCompass)) | 欲しいブロック・アイテム・生き物を 9 枠に登録すると、近くのそれを指す。箱の中身も探せる。 | 中 | **入れた**: 画面の上の方角に、家と荷物の向き | LGPL-3.0-or-later |
| [OK Zoomer](https://modrinth.com/mod/ok-zoomer) ([ソース](https://github.com/Up-Mods/OkZoomer)) | キーを押している間だけ画角を狭めて拡大する。ホイールで倍率を変えられる。 | 高 | **入れた**: 押している間、遠くを見る | All Rights Reserved |
| [Freecam](https://modrinth.com/mod/freecam) ([ソース](https://github.com/MinecraftFreecam/Freecam)) | 体を置いたまま、カメラだけを自由に飛ばす。 | 中 | 入れない | MIT |
| [Nimble（カメラ）](https://modrinth.com/mod/nimble) ([ソース](https://github.com/Snownee/Nimble)) | 一人称と三人称をなめらかにつなぐ。乗り物や滑空の時に自動で三人称にする。滑空中は画面を傾ける。 | 中 | 入れない | MIT |
| [Xaero's Minimap](https://modrinth.com/mod/xaeros-minimap) | 画面の隅に周囲の地図を出す。生き物・落とし物の点、目印、座標や時刻の表示もある。 | 高 | 後で: 小さな地図 | All Rights Reserved |
| [Xaero's World Map](https://modrinth.com/mod/xaeros-world-map) | 歩いた所が埋まっていく全画面の地図。M で開き、ホイールで拡大縮小、ドラッグで移動。 | 高 | 後で: 世界の地図 | All Rights Reserved |
| [ParCool（便利な動きだけ）](https://modrinth.com/mod/parcool) ([ソース](https://github.com/alRex-U/ParCool)) | 段差の乗り越え、崖つかまり、よじ登り、前転着地、ほふく、滑り込みなど。 | 中 | 後で: 1 段の自動の乗り上げ | LGPL-3.0 |
| [Comforts（寝袋）](https://modrinth.com/mod/comforts) ([ソース](https://github.com/illusivesoulworks/comforts)) | 寝袋は、復活地点を変えずに夜を飛ばせる持ち運びベッド。ハンモックは昼に寝て夜にする。 | 高 | **入れた**: ベッドで朝へ。寝る前の安全の確かめ | LGPL-3.0-or-later |
| [Cherished Worlds](https://modrinth.com/mod/cherished-worlds) ([ソース](https://github.com/illusivesoulworks/cherishedworlds)) | ワールド一覧で星を付けた物を上に固定し、削除ボタンを押せなくする。 | 中 | 入れない | LGPL-3.0-or-later |
| [World Preview](https://modrinth.com/mod/world-preview) ([ソース](https://github.com/caeruleusDraconis/world-preview)) | 新しいワールドを作る画面で、種ごとのバイオーム・高さ・建造物を地図で見られる。種の候補も保存できる。 | 中〜高 | 後で: 世界を作る前の眺め | 配布ページは Apache-2.0、リポジトリの LICENSE は CC0 1.0 の文面で、食い違っている |
| [Default Options](https://modrinth.com/mod/default-options) ([ソース](https://github.com/TwelveIterations/DefaultOptions)) | 配る側が決めた初期設定とキー割り当てを、本人の設定を上書きせずに渡す。 | 中 | 入れない | All Rights Reserved |
| [Picture Mode](https://modrinth.com/mod/picture-mode) ([ソース](https://codeberg.org/icanttellyou/PictureMode)) | 世界を斜め上から見た、遠近感のない絵として撮る画面。 | 中 | 入れない | LGPL-3.0 |
| [BetterF1](https://www.curseforge.com/minecraft/mc-mods/better-f1) ([ソース](https://github.com/UltimateBoomer/mc-betterf1)) | F1 を「全部表示 → 画面の情報だけ消す（手は残る）→ 全部消す」の 3 段にする。 | 高 | **入れた**: 表示を消す | MIT |
| [Extreme Sound Muffler](https://modrinth.com/mod/extreme_sound_muffler) ([ソース](https://github.com/LeoBeliik/ExtremeSoundMuffler)) | 最近鳴った音の一覧から選び、その音だけ小さくする。全体でも、場所を決めてでもできる。 | 中〜高 | 後で: 音ごとの大きさ | LGPL-3.0 |
| [Dynamic FPS](https://modrinth.com/mod/dynamic-fps) ([ソース](https://github.com/juliand665/Dynamic-FPS)) | 使っていない時の描画回数と音量を下げ、電力と熱を減らす。 | 高 | 後で: 裏にある時に休む | MIT |
| [Loot Journal](https://modrinth.com/mod/loot-journal) ([ソース](https://github.com/ObscuriaLithium/loot-journal)) | 拾った物と経験値を画面の端に短く出す。 | 高 | **入れた**: 拾った物の行をまとめる所だけ。見た目は別 | Obscuria Modding License v1.3 |
| [Lootr](https://modrinth.com/mod/lootr) ([ソース](https://github.com/LootrMinecraft/Lootr)) | 建造物の宝箱の中身を人ごとに別々にする。先に来た人に取り尽くされない。 | 中 | 入れない | リポジトリの LICENSE は MIT |
| Last Stand ([ソース](https://github.com/iglee42/laststand)) | 防具の付呪。死ぬはずのダメージを、経験値を払って体力 1 で耐える。 | 中 | 入れない | MIT |
| [Medium Core](https://modrinth.com/mod/alexs-mediumcore) ([ソース](https://github.com/AlexModGuy/Mediumcore)) | 普通と「死んだら終わり」の間の難度。死ぬたびに体力の上限が減り、特定の物を食べると戻る。 | 中 | 入れない | 前者は mods.toml に GNU LGPL、配布ページの検索結果では GPL-3.0 とあり食い違う |
| [Nowheel](https://modrinth.com/mod/nowheel) ([ソース](https://github.com/uku3lig/nowheel)) | ホイールで手持ちの枠が変わるのを止める。 | 中 | **入れた**: 数字とキーでもマスを選べる | MIT |
| [Visual Keybinder](https://www.curseforge.com/minecraft/mc-mods/raws-visual-keybinder) | キーボードの絵の上で、使用中のキー・重なっているキー・空いているキーを色で見せる。 | 中〜高 | 入れない | All Rights Reserved |
| [Configured / Catalogue](https://www.curseforge.com/minecraft/mc-mods/configured) ([ソース](https://github.com/MrCrayfish/Configured)) | Configured は設定ファイルの中身から設定画面を自動で作る。Catalogue は入っている Mod の一覧画面で、検索・更新の有無・設定への入口がある。 | 高 | 後で: 設定の一覧を決まりから作る | Configured は LGPL-3.0、Catalogue は MIT |
| [Updating World Icon](https://modrinth.com/mod/updating-world-icon) ([ソース](https://github.com/CursedFlames/MCTweaks)) | ワールド一覧の絵を、最初の 1 回だけでなく、ワールドに入るたびに撮り直す。 | 高 | 後で: 世界の一覧に写真 | MIT |

## 身に着ける物と、手の動き (後から調べた物)

配布ページと公開ソースの説明を読んだだけで、コード・文章・絵は使っていない。

| Mod | 何をするか | この Engine では | ライセンス |
|---|---|---|---|
| [Curios](https://github.com/TheIllusiveC4/Curios) | 防具とは別の、身に着ける所 (頭・首・背・手・指・腰など) の仕組み。どこに着けるかはデータの印で決まる | **入れた**: 所の並びと、着ける所をデータで決める | 表示を確かめていない |
| [Trinkets](https://github.com/emilyploszaj/trinkets) | 体の部位ごとにまとめた、同じ種類の仕組み | 入れない: 所が 8 つなので、まとめる必要が無い | MIT |
| [Artifacts](https://github.com/ochotonida/artifacts) | 作れず、見つけて手に入れる装身具。2 段跳び、吸い寄せ、焼けて出る、など | **入れた**: 効き目の考え方と、見つける楽しみ (影が落とす)。宝箱は後で | MIT |
| [Sophisticated Backpacks](https://modrinth.com/mod/sophisticated-backpacks) | 背に着けて、体に見える背負い袋。強化もできる | **入れた**: 背に着け、体に見える。強化は入れない | All Rights Reserved |
| [Hands-On Vanilla](https://github.com/Pocky-l/handson-vanilla) | 画面を開かず台の上で作業する。扉・作物・箱へ手が伸びる | **入れた**: 台に寄るカメラ、台の上の材料、伸びる手、箱のふた | MIT |
| [Cinematic Interactions](https://github.com/Okrekso/CinematicInteractions) | 台に寄るカメラと、材料を並べる手。離れても台に物が残る | **入れた**: 台に物が残る、いつもの画面との切り替え | MIT と All Rights Reserved の表示が食い違う |

## 物理・水・粒・手応え (後から調べた物)

ここも、説明を読んで仕組みだけを参考にした。コード・文章・絵は使っていない。

| Mod | 何をするか | この Engine では |
|---|---|---|
| [Valkyrien Skies 2](https://github.com/valkyrienskies/valkyrien-skies-2) | ブロックの集まりを、世界から離れた別の格子にして物理で動かす。船などの土台 | **土台を入れた**: 物ごとの小さな格子、質量・重心・慣性、浮力、動いたまま掘れること。船は後で |
| [VSplit](https://modrinth.com/mod/vsplit) | つながりの切れた塊を、別の物に分ける | **入れた**: 幹が切れると分かれる。世界から離れるのは、自然の木だけ |
| [Tree Physics](https://www.curseforge.com/projects/1522010) | 切った木が物理で倒れる | **入れた**: 切った向きへ倒れ、地面に残り、掘って素材にする |
| [Punchy](https://modrinth.com/mod/punchy-fpa) | 一人称の手の、遅れ・振り・手応え | **入れた**: 遅れて付いて来る手、道具の重さで変わる振り、着地の沈み、当たりの一瞬の停止。All Rights Reserved なので考え方だけ |
| [Subtle Effects](https://modrinth.com/project/subtle-effects) | 足元の土、火の粉、蛍などの控えめな粒 | **入れた**: 足元、火の粉、蛍、水しぶき、洞窟のほこり |
| [Particulate](https://modrinth.com/mod/particulate) | 環境に合わせた粒 | **入れた**: 滝つぼの粒。落ち葉は前からある |
