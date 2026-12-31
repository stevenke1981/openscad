// Assembly view and electrical schematic rendered directly from the filter project.
module.exports = ({board,components,cutoffHz}) => {
  const [,r,c]=components;
  const labelR = r.value>=1000 ? r.value/1000+" kΩ" : r.value+" Ω";
  const labelC = Number((c.value*1e9).toPrecision(8))+" nF";
  const cx=x=>74+24*x, cy=y=>625-24*y;
  const tracks=board.traces.map(t=>`<polyline points="${t.points.map(p=>[cx(p[0]),cy(p[1])].join(",")).join(" ")}"
    stroke="${t.layer===1?"#52e2cf":"#ffbb70"}" stroke-width="${24*t.width}" fill="none" stroke-linecap="round" stroke-linejoin="round"/>`).join("");
  const pads=board.pads.map(p=>`<g transform="translate(${cx(p.x)} ${cy(p.y)})">
    <circle r="${12*p.diameter}" fill="#f9d78e"/><circle r="${12*p.drill}" fill="#102e39" stroke="#b69054" stroke-width="1.5"/>
    <title>${p.name} / ${p.net}</title></g>`).join("");
  const parts=[["IN",3],["R1",13],["C1",22.5],["OUT",29]].map(([s,x])=>
    `<text x="${cx(x)}" y="313" text-anchor="middle">${s}</text>`).join("");
  return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1320 816" width="1320" height="816">
  <rect width="1320" height="816" fill="#f5f4ee"/>
  <g font-family="Arial, sans-serif" fill="#17333d">
  <text x="66" y="66" font-size="17" font-weight="bold" letter-spacing="3" fill="#157567">OPENSCAD   /   EDA STUDIO</text>
  <text x="66" y="127" font-size="48" font-weight="bold">RC low-pass filter</text>
  <text x="1254" y="63" text-anchor="end" font-size="17" letter-spacing="2">RC–01   /   REV A</text>
  <text x="1254" y="119" text-anchor="end" font-size="24">${cutoffHz.toFixed(2)} Hz  ·  −3.01 dB</text>
  <path d="M66 155H1254 M66 699H1254" stroke="#a5b6b4" stroke-width="2"/>
  <rect x="74" y="193" width="768" height="432" fill="#14584e" stroke="#103d3c" stroke-width="3"/>
  <rect x="87" y="206" width="742" height="406" fill="none" stroke="#307466"/>
  <g stroke="#bfdbcc" stroke-width="3" fill="none">
    <path d="M109 347h74v132h-74z M733 347h74v132h-74z M109 335h74 M733 335h74"/>
    <rect x="309.2" y="351.4" width="153.6" height="67.2"/>
    <rect x="546.8" y="346.6" width="134.4" height="196.8"/>
    <path d="M118 497h56 M129 508h34 M138 519h16 M742 497h56 M753 508h34 M762 519h16"/>
  </g>
  ${tracks}${pads}
  <g fill="#fffbed" font-size="24" font-weight="bold">${parts}</g>
  <g fill="#c2e6df" font-size="19" text-anchor="middle">
    <text x="386" y="454">${labelR}</text><text x="614" y="574">${labelC}</text>
  </g>
  <g font-size="19">
    <path d="M75 662h38" stroke="#149887" stroke-width="7"/>
    <text x="126" y="669">L1 signal</text>
    <path d="M263 662h38" stroke="#dc832f" stroke-width="7"/>
    <text x="314" y="669">L2 return</text>
    <text x="842" y="669" text-anchor="end">Top view  /  32 × 18 mm</text>
  </g>
  <text x="895" y="213" font-size="17" font-weight="bold" fill="#157567" letter-spacing="2">SCHEMATIC</text>
  <g fill="none" stroke="#193b44" stroke-width="3.6" stroke-linejoin="round">
    <path d="M920 307h56v-16h94v32h-94v-16 M1070 307h157 M1126 307v57 M1098 364h56 M1098 379h56 M1126 379v62 M920 441h307 M1126 441v16 M1104 457h44 M1112 465h28 M1120 473h12"/>
    <circle cx="920" cy="307" r="6"/><circle cx="1227" cy="307" r="6"/>
    <circle cx="920" cy="441" r="6"/><circle cx="1227" cy="441" r="6"/>
    <circle cx="1126" cy="307" r="4" fill="#193b44"/><circle cx="1126" cy="441" r="4" fill="#193b44"/>
  </g>
  <g font-size="18">
   <text x="895" y="282">IN</text><text x="1203" y="282">OUT</text>
   <text x="905" y="378">J1</text><text x="1214" y="378">J2</text>
   <text x="1023" y="266" text-anchor="middle">R1 · ${labelR}</text>
   <text x="1083" y="362" text-anchor="end">C1</text><text x="1083" y="387" text-anchor="end">${labelC}</text>
  </g>
  <path d="M895 512H1254" stroke="#a5b6b4" stroke-width="2"/>
  <text x="895" y="554" font-size="17" font-weight="bold" fill="#157567" letter-spacing="2">CONNECTIONS</text>
  <g font-size="20">
   <text x="895" y="592">J1.1</text><text x="985" y="592">Signal in</text>
   <text x="895" y="628">J2.1</text><text x="985" y="628">Filtered output</text>
   <text x="895" y="664">Pin 2</text><text x="985" y="664">Common ground</text>
   <text x="66" y="755">2 layers   /   1.6 mm FR-4   /   8 plated holes</text>
   <text x="1254" y="755" text-anchor="end">Ideal source · High-impedance load</text>
  </g></g></svg>`;
};
