module.exports=({signals})=>{
 const strokes=[],line=points=>strokes.push({layer:"top",widthMm:.16,points});
 const glyph={0:"0CE20",1:"AD1",2:"CE8602",3:"CE20 86",4:"C68 E2",5:"EC6820",6:"EC0286",7:"CE0",8:"0CE20 68",9:"2EC68",
 A:"09DB2 68",B:"0CDB860 8520",C:"EC02",D:"0CDB520",E:"EC02 68",F:"0CE 68",G:"EC0287",H:"C0 E2 68",I:"CE D1 02",J:"E203",K:"C0 E62",L:"C02",M:"0C7E2",N:"0C2E",O:"0CE20",P:"0CE86",Q:"0CE20 42",R:"0CE86 62",S:"EC6820",T:"CE D1",U:"C02E",V:"C31 15E",W:"C042E",X:"C2 E0",Y:"C7E 71",Z:"CE02"};
 function label(x,y,text){
   for(const c of text){
     for(const s of glyph[c].split(" "))line([...s].map(k=>[+(x+.46*(parseInt(k,16)%3)).toFixed(3),+(y+.37*Math.floor(parseInt(k,16)/3)).toFixed(3)]));
     x+=1.4;
   }
 }
 for(const s of signals){
   const y=s.y;
   label(7,y-.74,s.net);
   label(18.8,y-.74,String(+s.r[1]));
   line([[23,y-.96],[28.38,y-.96],[28.38,y+.96],[23,y+.96],[23,y-.96]]);
 }
 for(const y of [53.26,32.94,20.24])label(7,y-.74,"G");
 label(7,39.82,"VT");label(2,56,"J1");label(12,56,"JP1");label(21,56,"UART");
 label(2,35,"J2");label(12,33,"JP2");label(22,33,"JTAG");
 label(22,36,"SPI");label(10.2,36.25,"VT");label(19.2,36.25,"G");
 label(5,15.4,"BOOT");label(15,15.4,"EN");
 label(24.3,15.3,"JP3");label(26.54,7.7,"M");label(29.08,7.7,"W");
 label(10,2,"RESCUE");label(22,2,"A");label(42,2,"USB");label(39,30,"S3DEVKITC1");
 label(37,54,"ESP32S3");
 return {strokes};
};
