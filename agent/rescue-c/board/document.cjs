// Run in a generated output directory with sharp and pdf-lib available.
const sharp=require("sharp"), {PDFDocument}=require("pdf-lib"), fs=require("node:fs");
(async()=>{
 const pages=JSON.parse(fs.readFileSync("pages.json","utf8"));
 const pdf=await PDFDocument.create();
 pdf.setTitle("Rescue C / PCB, BOM, schematics and pinout");
 pdf.setCreationDate(new Date(0));pdf.setModificationDate(new Date(0));
 for(const name of pages){
   const data=await sharp(name+".svg").png().toBuffer();
   fs.writeFileSync(name+".png",data);
   const image=await pdf.embedPng(data);
   pdf.addPage([980,690]).drawImage(image,{x:0,y:0,width:980,height:690});
 }
 fs.writeFileSync("Rescue-C.pdf",await pdf.save());
 const check=await PDFDocument.load(fs.readFileSync("Rescue-C.pdf"));
 if(check.getPageCount()!==pages.length)throw Error("PDF page count mismatch");
 console.log(check.getPageCount(),"pages");
})().catch(e=>{console.error(e);process.exitCode=1;});
